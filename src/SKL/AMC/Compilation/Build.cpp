/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include "SKL/AMC/Compilation/Build.h"
#include "SKL/AMC/Private/Support/File.h"
#include "SKL/AMC/Support/CommandLine.h"
#include "SKL/AMC/Support/Owned.h"
#include "SKL/AMC/Support/OwnerLayout.h"
#include "SKL/AMC/Support/Process.h"
#include "SKL/AMC/Compilation/Config.h"
#include "SKL/AMC/Compilation/Meta.h"
#include "SKL/AMC/Compilation/Provider.h"
#include "SKL/AMC/Diagnostics/Diagnostics.h"
#include "SKL/AMC/IR/Artifact.h"
#include "SKL/AMC/IR/CallAbi.h"
#include "SKL/AMC/IR/LoweringJson.h"
#include "SKL/AMC/Lang/Target.h"
#include "SKL/AMC/Pass/Lowering.h"
#include "SKL/AMC/Pass/Pipeline.h"
#include "SKL/AMC/Semantic/Serialize.h"
#include "SKL/AMC/Semantic/Sync.h"
#include "SKL/AMC/Util/Error.h"

#include <llvm/Support/CommandLine.h>
#include <llvm/Support/FileSystem.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "SKL/AMC/Compilation/Cache.h"

namespace skl::amc::compilation {
namespace {

// A name-based configuration reference is only safe when it names one ABI
// entry. Overloads share the source name, so selecting the first match would
// silently bind an arbitrary call shape; fail closed with the same diagnostic
// used by [[interface]] / [[implements]].
const amc::Function *find_unique_function(
    const amc::ABIModule &module, const std::string &name, const char *what, std::string &error) {
    const amc::Function *found = nullptr;
    size_t count = 0;
    for (const auto &function : module.functions)
        if (function.name == name) {
            if (found == nullptr) found = &function;
            ++count;
        }
    if (count == 0) {
        error = std::string(what) + " references unknown function: " + name;
        return nullptr;
    }
    if (count > 1) {
        error = std::string(what)
              + " is ambiguous over overloads: "
              + name
              + " (reference a unique symbol or thunk, not the overloaded source name)";
        return nullptr;
    }
    return found;
}

int find_unique_function_index(
    const amc::ABIModule &module, const std::string &name, const char *what, std::string &error) {
    const amc::Function *function = find_unique_function(module, name, what, error);
    if (function == nullptr) return -1;
    return static_cast<int>(function - module.functions.data());
}

}   // namespace

namespace fs = std::filesystem;
using amc::util::fail;
using amc::util::read_error_category;
using amc::util::usage_error;

namespace {

// Resolve the `[[owned]]` ownership declarations against the frontend module:
// map each declared value type and its create/destroy entry points to their
// stable TypeID / signature hashes before projection.
bool resolve_ownership(const toml::table &config, amc::ABIModule &module, std::string &error) {
    const auto *owned = config["owned"].as_array();
    if (!owned) return true;
    const auto find_type = [&](const std::string &name) -> const amc::Type * {
        for (const auto &type : module.types)
            if (type.name == name) return &type;
        return nullptr;
    };
    for (auto &&entry : *owned) {
        const auto *table = entry.as_table();
        if (!table) continue;
        const std::string type_name = (*table)["type"].value_or("");
        if (type_name.empty()) {
            error = "[[owned]] requires a type";
            return false;
        }
        const amc::Type *type = find_type(type_name);
        if (!type) {
            error = "[[owned]] references unknown type: " + type_name;
            return false;
        }
        amc::OwnedType record;
        record.type_id = type->id;
        std::string create = (*table)["create"].value_or("");
        std::string destroy = (*table)["destroy"].value_or("");
        if (create == "auto") create = amc::support::auto_create_name(type_name);
        if (destroy == "auto") destroy = amc::support::auto_destroy_name(type_name);
        if (!create.empty()) {
            const amc::Function *function = find_unique_function(module, create, "[[owned]] create", error);
            if (!function) return false;
            record.create = function->signature;
        }
        if (!destroy.empty()) {
            const amc::Function *function = find_unique_function(module, destroy, "[[owned]] destroy", error);
            if (!function) return false;
            record.destroy = function->signature;
        }
        if (destroy.empty()) {
            error = "[[owned]] release policy requires a destroy function: " + type_name;
            return false;
        }
        module.owned.push_back(record);
    }
    return true;
}

amc::OwnershipMode parse_ownership_mode(const std::string &mode) {
    if (mode == "borrowed" || mode == "borrow") return amc::OwnershipMode::BORROWED;
    // `owned-view` is the ABIX owned-view parameter transport: the callee copies
    // the payload and releases the caller's allocation through the owner. It is
    // an owned interaction, not a borrowed one.
    if (mode == "owned" || mode == "owned-view" || mode == "owned_view") return amc::OwnershipMode::OWNED;
    if (mode == "copy") return amc::OwnershipMode::COPY;
    return amc::OwnershipMode::UNSPECIFIED;
}

// Resolve `[[contract]]` declarations into per-interaction ownership records:
// the mode of a function's return value and of its positional parameters, and
// the release entry point of an `owned` return.
bool resolve_contracts(const toml::table &config, amc::ABIModule &module, std::string &error) {
    const auto *contracts = config["contract"].as_array();
    if (!contracts) return true;
    std::vector<uint32_t> parameter_base(module.functions.size(), 0);
    uint32_t running = 0;
    for (size_t i = 0; i < module.functions.size(); ++i) {
        parameter_base[i] = running;
        running += static_cast<uint32_t>(module.functions[i].params.size());
    }
    for (auto &&entry : *contracts) {
        const auto *table = entry.as_table();
        if (!table) continue;
        const std::string function_name = (*table)["function"].value_or("");
        if (function_name.empty()) {
            error = "[[contract]] requires a function";
            return false;
        }
        const int index = find_unique_function_index(module, function_name, "[[contract]]", error);
        if (index < 0) return false;
        const amc::Function &function = module.functions[static_cast<size_t>(index)];
        const std::string returns = (*table)["returns"].value_or("");
        if (!returns.empty()) {
            amc::OwnershipContract contract;
            contract.target = amc::OwnershipTarget::RETURN;
            contract.target_index = static_cast<uint32_t>(index);
            contract.mode = parse_ownership_mode(returns);
            const std::string release = (*table)["release"].value_or("");
            if (release == "auto") {
                const auto find_type_by_id = [&](amc::Hash128 id) -> const amc::Type * {
                    for (const auto &type : module.types)
                        if (type.id == id) return &type;
                    return nullptr;
                };
                amc::Hash128 pointee{};
                if (const amc::Type *return_type = find_type_by_id(function.return_type);
                    return_type != nullptr && return_type->kind == amc::TypeKind::POINTER) {
                    for (const auto &ref : module.pointees)
                        if (ref.pointer == return_type->id) {
                            pointee = ref.pointee;
                            break;
                        }
                }
                const amc::OwnedType *owned = nullptr;
                for (const auto &record : module.owned)
                    if (record.type_id == pointee) {
                        owned = &record;
                        break;
                    }
                if (owned == nullptr || owned->destroy == amc::Hash128{}) {
                    error = "[[contract]] release = \"auto\" requires [[owned]] for the return type: " + function_name;
                    return false;
                }
                contract.release = owned->destroy;
            } else if (!release.empty()) {
                const int release_index = find_unique_function_index(module, release, "[[contract]] release", error);
                if (release_index < 0) return false;
                contract.release = module.functions[static_cast<size_t>(release_index)].signature;
            }
            if (contract.mode == amc::OwnershipMode::OWNED && release.empty()) {
                error = "[[contract]] owned return requires a release function: " + function_name;
                return false;
            }
            module.contracts.push_back(contract);
        }
        if (auto *params = (*table)["params"].as_array()) {
            size_t position = 0;
            for (auto &&value : *params) {
                const std::string mode = value.value_or("");
                if (mode.empty()) {
                    ++position;
                    continue;
                }
                if (position >= function.params.size()) {
                    error = "[[contract]] has more params than " + function_name + " declares";
                    return false;
                }
                amc::OwnershipContract contract;
                contract.target = amc::OwnershipTarget::PARAM;
                contract.target_index = parameter_base[static_cast<size_t>(index)] + static_cast<uint32_t>(position);
                contract.mode = parse_ownership_mode(mode);
                module.contracts.push_back(contract);
                ++position;
            }
        }
    }
    return true;
}

// Parse a non-zero u64 from either a TOML integer or a numeric string (the
// string form covers values above INT64_MAX).
bool parse_u64_node(const toml::node *node, uint64_t &value) {
    if (node == nullptr) return false;
    if (const auto integer = node->value<int64_t>()) {
        if (*integer > 0) {
            value = static_cast<uint64_t>(*integer);
            return true;
        }
        return false;
    }
    if (const auto text = node->value<std::string>()) {
        errno = 0;
        char *end = nullptr;
        const unsigned long long parsed = std::strtoull(text->c_str(), &end, 0);
        if (errno == 0 && end != text->c_str() && *end == '\0' && parsed != 0) {
            value = static_cast<uint64_t>(parsed);
            return true;
        }
    }
    return false;
}

// Parse the v2 error identity domain. A domain is a non-zero 64-bit value. The
// old v1 schema had no domain, so its absence is reported as an unsupported
// contract rather than defaulted.
bool parse_error_domain(const toml::table &table, const std::string &function, uint64_t &domain, std::string &error) {
    if (parse_u64_node(table.get("domain"), domain)) return true;
    error = table.get("domain") == nullptr
              ? "[[error]] requires domain (v1 error contracts are no longer supported): " + function
              : "[[error]] domain must be a non-zero u64 (integer or numeric string): " + function;
    return false;
}

// Parse an optional v2 generic-condition mapping. Names use the frozen EPCD
// spellings (`invalid_argument`, `std::errc::invalid_argument`, ...); an integer
// is accepted verbatim so a future/unknown condition keeps its numeric identity.
bool parse_condition_node(const toml::node *node, int32_t &condition) {
    if (node == nullptr) {
        condition = static_cast<int32_t>(amc::GenericCondition::UNKNOWN);
        return true;
    }
    if (const auto value = node->value<int64_t>()) {
        if (*value >= INT32_MIN && *value <= INT32_MAX) {
            condition = static_cast<int32_t>(*value);
            return true;
        }
        return false;
    }
    if (const auto text = node->value<std::string>()) {
        if (const auto parsed = amc::parse_generic_condition(*text)) {
            condition = static_cast<int32_t>(*parsed);
            return true;
        }
    }
    return false;
}

bool parse_error_condition(
    const toml::table &table, const std::string &function, int32_t &condition, std::string &error) {
    if (parse_condition_node(table.get("condition"), condition)) return true;
    error = "[[error]] condition is not a known GenericCondition: " + function;
    return false;
}

// Resolve `[[error-set]]` declarations into named code tables. The set identity
// is a hash of its name; codes are appended to the module-wide code table.
bool resolve_error_sets(const toml::table &config, amc::ABIModule &module, std::string &error) {
    const auto *sets = config["error-set"].as_array();
    if (!sets) return true;
    for (auto &&entry : *sets) {
        const auto *table = entry.as_table();
        if (!table) continue;
        const std::string name = (*table)["name"].value_or("");
        if (name.empty()) {
            error = "[[error-set]] requires a name";
            return false;
        }
        for (const auto &existing : module.error_sets)
            if (existing.name == name) {
                error = "duplicate [[error-set]]: " + name;
                return false;
            }
        amc::ErrorSet set;
        set.id = amc::error_set_identity(name);
        set.name = name;
        if (const toml::node *domain = table->get("domain")) {
            if (!parse_u64_node(domain, set.domain)) {
                error = "[[error-set]] domain must be a non-zero u64: " + name;
                return false;
            }
        }
        if (!parse_condition_node(table->get("condition"), set.condition)) {
            error = "[[error-set]] condition is not a known GenericCondition: " + name;
            return false;
        }
        set.code_begin = static_cast<uint32_t>(module.error_codes.size());
        if (const auto *codes = (*table)["code"].as_array()) {
            for (auto &&code_entry : *codes) {
                const auto *code_table = code_entry.as_table();
                if (!code_table) continue;
                amc::ErrorCode code;
                code.set_id = set.id;
                code.name = (*code_table)["name"].value_or("");
                if (code.name.empty()) {
                    error = "[[error-set.code]] requires a name: " + name;
                    return false;
                }
                const auto value = (*code_table)["value"].value<int64_t>();
                if (!value || *value <= 0 || *value > INT32_MAX) {
                    error = "[[error-set.code]] value must be a positive i32: " + name + "." + code.name;
                    return false;
                }
                code.value = static_cast<int32_t>(*value);
                if (!parse_condition_node(code_table->get("condition"), code.condition)) {
                    error = "[[error-set.code]] condition is not a known GenericCondition: " + name + "." + code.name;
                    return false;
                }
                if (code_table->get("condition") == nullptr) code.condition = set.condition;
                for (uint32_t i = 0; i < set.code_count; ++i)
                    if (module.error_codes[set.code_begin + i].value == code.value) {
                        error = "duplicate [[error-set.code]] value: " + name + "." + std::to_string(code.value);
                        return false;
                    }
                module.error_codes.push_back(std::move(code));
                ++set.code_count;
            }
        }
        module.error_sets.push_back(std::move(set));
    }
    return true;
}

// Resolve `[[error]]` declarations into per-function error-boundary records.
bool auto_link_rust_error_set(const amc::semantic::SemanticModule &semantic, const std::string &function_name,
    amc::ErrorContract &contract, amc::ABIModule &module) {
    if (contract.error_set.lo != 0 || contract.error_set.hi != 0) return true;
    const amc::semantic::RustError *matched = nullptr;
    for (const auto &candidate : semantic.rust.errors) {
        for (const auto &function : candidate.functions) {
            const std::string suffix = "::" + function_name;
            const bool same = function == function_name
                           || (function.size() >= suffix.size()
                               && function.compare(function.size() - suffix.size(), suffix.size(), suffix) == 0);
            if (same) {
                matched = &candidate;
                break;
            }
        }
        if (matched != nullptr) break;
    }
    if (matched == nullptr || matched->name.empty()) return true;

    amc::ErrorSet *set = nullptr;
    for (auto &candidate : module.error_sets)
        if (candidate.name == matched->name) {
            set = &candidate;
            break;
        }
    if (set == nullptr) {
        amc::ErrorSet created;
        created.id = amc::error_set_identity(matched->name);
        created.name = matched->name;
        created.domain = contract.domain;
        created.condition = static_cast<int32_t>(amc::GenericCondition::UNKNOWN);
        created.code_begin = static_cast<uint32_t>(module.error_codes.size());
        for (const auto &variant : matched->variants) {
            int64_t value = 0;
            try {
                value = std::stoll(variant.discriminant);
            } catch (...) {
                continue;
            }
            if (value <= 0 || value > INT32_MAX) continue;
            amc::ErrorCode code;
            code.set_id = created.id;
            code.name = variant.name;
            code.value = static_cast<int32_t>(value);
            code.condition = static_cast<int32_t>(amc::GenericCondition::UNKNOWN);
            module.error_codes.push_back(std::move(code));
            ++created.code_count;
        }
        module.error_sets.push_back(std::move(created));
        set = &module.error_sets.back();
    }
    contract.error_set = set->id;
    return true;
}

bool resolve_errors(const toml::table &config, amc::ABIModule &module, const amc::semantic::SemanticModule &semantic,
    std::string &error) {
    if (!resolve_error_sets(config, module, error)) return false;
    const auto *errors = config["error"].as_array();
    if (!errors) return true;
    for (auto &&entry : *errors) {
        const auto *table = entry.as_table();
        if (!table) continue;
        const std::string function_name = (*table)["function"].value_or("");
        if (function_name.empty()) {
            error = "[[error]] requires a function";
            return false;
        }
        const int index = find_unique_function_index(module, function_name, "[[error]]", error);
        if (index < 0) return false;
        amc::ErrorContract contract;
        contract.function_index = static_cast<uint32_t>(index);
        if (!parse_error_domain(*table, function_name, contract.domain, error)) return false;
        if (!parse_error_condition(*table, function_name, contract.condition, error)) return false;
        const std::string error_set_name = (*table)["error_set"].value_or("");
        if (!error_set_name.empty()) {
            const auto found = std::find_if(module.error_sets.begin(), module.error_sets.end(),
                [&](const amc::ErrorSet &set) { return set.name == error_set_name; });
            if (found == module.error_sets.end()) {
                error = "[[error]] references an unknown error set: " + error_set_name;
                return false;
            }
            if (found->domain != 0 && found->domain != contract.domain) {
                error = "[[error]] domain does not match error set " + error_set_name + ": " + function_name;
                return false;
            }
            contract.error_set = found->id;
        }
        const std::string status = (*table)["status"].value_or(std::string("return"));
        contract.success_value = (*table)["success"].value_or(int64_t{0});
        const int64_t value = (*table)["value"].value_or(int64_t{-1});
        contract.value_parameter = value < 0 ? UINT32_MAX : static_cast<uint32_t>(value);
        const amc::Function &function = module.functions[static_cast<size_t>(index)];
        // An `abix_result_*` aggregate return carries status/value as fields.
        // C++/Rust expose thunks already record this explicitly; accept the
        // same convention from a source frontend (for example Zig) that returns
        // a synthesized result record.
        bool return_field = status == "return_field";
        if (!return_field && (status == "return" || status.empty())) {
            for (const auto &type : module.types)
                if (type.id == function.return_type
                    && type.kind == amc::TypeKind::RECORD
                    && type.name.rfind("abix_result_", 0) == 0)
                    return_field = true;
        }
        if (return_field) {
            contract.status_source = amc::StatusSource::RETURN_FIELD;
            const amc::Type *result = nullptr;
            for (const auto &type : module.types)
                if (type.id == function.return_type) result = &type;
            if (result == nullptr || result->kind != amc::TypeKind::RECORD) {
                error = "[[error]] return_field requires a record return: " + function_name;
                return false;
            }
            int status_field = -1;
            int value_field = -1;
            for (uint32_t i = 0; i < result->field_count; ++i) {
                const auto &field = module.fields[result->field_begin + i];
                if (field.name == "status") status_field = static_cast<int>(i);
                if (field.name == "value") value_field = static_cast<int>(i);
            }
            if (status_field < 0) {
                error = "[[error]] return_field requires a status field: " + function_name;
                return false;
            }
            contract.status_parameter = static_cast<uint32_t>(status_field);
            if (value_field >= 0 && contract.value_parameter == UINT32_MAX)
                contract.value_parameter = static_cast<uint32_t>(value_field);
        } else {
            contract.status_source =
                status == "parameter" ? amc::StatusSource::PARAMETER : amc::StatusSource::RETURN_VALUE;
            if (contract.value_parameter != UINT32_MAX && contract.value_parameter >= function.params.size()) {
                error = "[[error]] value parameter is out of range: " + function_name;
                return false;
            }
        }
        auto_link_rust_error_set(semantic, function_name, contract, module);
        module.errors.push_back(contract);
    }
    return true;
}

// Resolve `[[interface]]` and `[[implements]]` declarations into the
// non-intrusive interface contract. An interface is an independent, named,
// versioned contract whose identity is a content hash over its name, version
// and ordered method signatures. A concrete type implements it through an
// adapter binding per method; no language's private vtable layout is used.
//
//   [[interface]]
//   name = "IRenderer"
//   version = 1
//   methods = ["draw", "resize"]          # function names, order = slot order
//
//   [[implements]]
//   interface = "IRenderer"
//   type = "Renderer"
//   methods = ["Renderer_draw", "Renderer_resize"]
bool resolve_interfaces(const toml::table &config, amc::ABIModule &module, std::string &error) {
    const auto *interfaces = config["interface"].as_array();
    if (interfaces) {
        for (auto &&entry : *interfaces) {
            const auto *table = entry.as_table();
            if (!table) continue;
            const std::string name = (*table)["name"].value_or("");
            if (name.empty()) {
                error = "[[interface]] requires a name";
                return false;
            }
            for (const auto &existing : module.interfaces)
                if (existing.name == name) {
                    error = "duplicate [[interface]]: " + name;
                    return false;
                }
            const auto *methods = (*table)["methods"].as_array();
            if (!methods || methods->empty()) {
                error = "[[interface]] requires at least one method: " + name;
                return false;
            }
            amc::InterfaceRecord record;
            record.name = name;
            record.version = static_cast<uint32_t>((*table)["version"].value_or(int64_t{1}));
            record.method_begin = static_cast<uint32_t>(module.interface_methods.size());
            record.method_count = 0;
            for (auto &&value : *methods) {
                const std::string method_name = value.value_or("");
                const amc::Function *function = nullptr;
                size_t matches = 0;
                for (const auto &candidate : module.functions)
                    if (candidate.name == method_name) {
                        if (function == nullptr) function = &candidate;
                        ++matches;
                    }
                if (matches == 0) {
                    error = "[[interface]] method references an unknown function: " + method_name;
                    return false;
                }
                if (matches > 1) {
                    error = "[[interface]] method is ambiguous over overloads: "
                          + method_name
                          + " (give each overload a distinct exported name or thunk)";
                    return false;
                }
                amc::InterfaceMethod method;
                method.interface_id = Hash128{};   // filled once the id is known
                method.name = function->name;
                method.signature = function->signature;
                method.return_type = function->return_type;
                method.parameters = function->params;
                method.slot = record.method_count;
                module.interface_methods.push_back(std::move(method));
                ++record.method_count;
            }
            record.id = amc::interface_hash(record, module.interface_methods);
            for (uint32_t i = 0; i < record.method_count; ++i)
                module.interface_methods[record.method_begin + i].interface_id = record.id;
            module.interfaces.push_back(record);
        }
    }
    const auto *implementations = config["implements"].as_array();
    if (implementations) {
        for (auto &&entry : *implementations) {
            const auto *table = entry.as_table();
            if (!table) continue;
            const std::string interface_name = (*table)["interface"].value_or("");
            const std::string type_name = (*table)["type"].value_or("");
            if (interface_name.empty() || type_name.empty()) {
                error = "[[implements]] requires an interface and a type";
                return false;
            }
            const amc::InterfaceRecord *contract = nullptr;
            for (const auto &candidate : module.interfaces)
                if (candidate.name == interface_name) {
                    contract = &candidate;
                    break;
                }
            if (!contract) {
                error = "[[implements]] references an unknown interface: " + interface_name;
                return false;
            }
            const amc::Hash128 concrete = amc::find_type_id_by_spelling(module, type_name);
            if (concrete == Hash128{}) {
                error = "[[implements]] references an unknown type: " + type_name;
                return false;
            }
            // Interface methods ordered by slot.
            std::vector<const amc::InterfaceMethod *> ordered;
            for (uint32_t i = 0; i < contract->method_count; ++i)
                ordered.push_back(&module.interface_methods[contract->method_begin + i]);
            std::sort(ordered.begin(), ordered.end(),
                [](const amc::InterfaceMethod *a, const amc::InterfaceMethod *b) { return a->slot < b->slot; });
            const auto *methods = (*table)["methods"].as_array();
            if (!methods || methods->size() != ordered.size()) {
                error = "[[implements]] must bind every interface method of " + interface_name;
                return false;
            }
            amc::InterfaceImplementation implementation;
            implementation.interface_id = contract->id;
            implementation.concrete_type = concrete;
            implementation.binding_begin = static_cast<uint32_t>(module.method_bindings.size());
            implementation.binding_count = 0;
            size_t position = 0;
            for (auto &&value : *methods) {
                const std::string function_name = value.value_or("");
                const amc::Function *function = nullptr;
                size_t matches = 0;
                for (const auto &candidate : module.functions)
                    if (candidate.name == function_name) {
                        if (function == nullptr) function = &candidate;
                        ++matches;
                    }
                if (matches == 0) {
                    error = "[[implements]] method references an unknown function: " + function_name;
                    return false;
                }
                if (matches > 1) {
                    error = "[[implements]] method is ambiguous over overloads: "
                          + function_name
                          + " (bind a distinct thunk symbol instead)";
                    return false;
                }
                amc::MethodBinding binding;
                binding.interface_id = contract->id;
                binding.method_signature = ordered[position]->signature;
                binding.slot = ordered[position]->slot;
                binding.native_function = function->signature;
                module.method_bindings.push_back(binding);
                ++implementation.binding_count;
                ++position;
            }
            module.implementations.push_back(implementation);
        }
    }
    return true;
}

// Parse a make-style depfile (`target: dep1 dep2 \` with line continuations
// and backslash-escaped spaces) into its dependency paths. This is the include
// closure the C++ frontend reports, and it is what makes a header change
// invalidate the cache without it being named anywhere in the config.
std::vector<std::string> parse_makefile_dependencies(const std::string &text) {
    std::vector<std::string> paths;
    const size_t colon = text.find(':');
    std::string dependencies = colon == std::string::npos ? text : text.substr(colon + 1);
    std::string token;
    bool escaped = false;
    const auto flush = [&]() {
        if (!token.empty()) {
            paths.push_back(token);
            token.clear();
        }
    };
    for (const char c : dependencies) {
        if (escaped) {
            if (c == '\n' || c == '\r') {
                // line continuation: a separator, not part of a token
                flush();
            } else {
                token.push_back(c);
            }
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            flush();
        } else {
            token.push_back(c);
        }
    }
    flush();
    return paths;
}

// Map the resolved ABI ownership contracts back onto the semantic model before
// lowering. A `[[contract]]` names a source function, but the ownership record
// is an interaction-level fact: lowering links it to the ABI signature and the
// parameter index once, so each backend consumes the result instead of
// re-resolving names.
void attach_semantic_ownership(amc::ABIModule &module, amc::semantic::SemanticModule &semantic) {
    const auto semantic_id = [&](amc::Hash128 signature) -> amc::semantic::SemanticFuncId {
        for (const auto &function : semantic.functions)
            if (function.abi_signature == signature) return function.id;
        return {};
    };
    std::vector<uint32_t> parameter_base(module.functions.size(), 0);
    uint32_t running = 0;
    for (size_t i = 0; i < module.functions.size(); ++i) {
        parameter_base[i] = running;
        running += static_cast<uint32_t>(module.functions[i].params.size());
    }
    const auto function_for_parameter = [&](uint32_t target_index) -> int {
        for (size_t i = 0; i < module.functions.size(); ++i)
            if (target_index >= parameter_base[i]
                && target_index < parameter_base[i] + module.functions[i].params.size())
                return static_cast<int>(i);
        return -1;
    };
    const auto duplicate = [&](const amc::semantic::SemanticOwner &candidate) {
        for (auto &existing : semantic.ownership)
            if (existing.function == candidate.function
                && existing.interaction == candidate.interaction
                && existing.index == candidate.index) {
                if (!existing.release.valid()) existing.release = candidate.release;
                if (existing.ownership == amc::semantic::OwnershipKind::UNSPECIFIED)
                    existing.ownership = candidate.ownership;
                if (existing.lifetime == amc::semantic::LifetimeKind::UNKNOWN) existing.lifetime = candidate.lifetime;
                return true;
            }
        return false;
    };

    for (const auto &contract : module.contracts) {
        amc::semantic::SemanticOwner ownership;
        uint32_t function_index = contract.target_index;
        if (contract.target == amc::OwnershipTarget::PARAM) {
            const int index = function_for_parameter(contract.target_index);
            if (index < 0) continue;
            function_index = static_cast<uint32_t>(index);
            ownership.interaction = amc::semantic::InteractionKind::PARAM;
            ownership.index = contract.target_index - parameter_base[function_index];
        } else {
            ownership.interaction = amc::semantic::InteractionKind::RETURN;
        }
        if (function_index >= module.functions.size()) continue;
        ownership.function = semantic_id(module.functions[function_index].signature);
        if (!ownership.function.valid()) continue;
        switch (contract.mode) {
            case amc::OwnershipMode::BORROWED: ownership.ownership = amc::semantic::OwnershipKind::BORROWED; break;
            case amc::OwnershipMode::OWNED:    ownership.ownership = amc::semantic::OwnershipKind::OWNED; break;
            case amc::OwnershipMode::COPY:     ownership.ownership = amc::semantic::OwnershipKind::TRANSFERRED; break;
            default:                           ownership.ownership = amc::semantic::OwnershipKind::UNSPECIFIED; break;
        }
        ownership.release = semantic_id(contract.release);
        if (!duplicate(ownership)) semantic.ownership.push_back(std::move(ownership));
    }

    // `[[owned]]` is a create/destroy pair. Record the create return value as an
    // owned interaction so the same lowering result carries the handle policy.
    for (const auto &record : module.owned) {
        amc::semantic::SemanticOwner ownership;
        ownership.function = semantic_id(record.create);
        if (!ownership.function.valid()) continue;
        ownership.interaction = amc::semantic::InteractionKind::RETURN;
        ownership.ownership = amc::semantic::OwnershipKind::OWNED;
        ownership.lifetime = amc::semantic::LifetimeKind::CALLER;
        ownership.release = semantic_id(record.destroy);
        if (!duplicate(ownership)) semantic.ownership.push_back(std::move(ownership));
    }
}

// Keep only the lowered entities that survive symbol projection. The lowering
// sidecar describes the artifact it sits next to, not the whole frontend
// module, so an unexported entity must not appear in `<artifact>.lowering`.
amc::ir::LoweringResult project_lowering(const amc::ir::LoweringResult &lowering, const amc::ABIModule &projected) {
    std::set<std::pair<uint64_t, uint64_t>> types;
    std::set<std::pair<uint64_t, uint64_t>> functions;
    for (const auto &type : projected.types)
        types.emplace(type.id.lo, type.id.hi);
    for (const auto &function : projected.functions)
        functions.emplace(function.signature.lo, function.signature.hi);

    amc::ir::LoweringResult result;
    result.rules_version = lowering.rules_version;
    for (const auto &type : lowering.types) {
        if (types.count({type.abi.lo, type.abi.hi}) == 0) continue;
        amc::ir::LoweredType projected_type = type;
        projected_type.abi_index = UINT32_MAX;
        for (uint32_t i = 0; i < projected.types.size(); ++i)
            if (projected.types[i].id == projected_type.abi) {
                projected_type.abi_index = i;
                break;
            }
        result.types.push_back(std::move(projected_type));
    }
    for (const auto &function : lowering.functions) {
        if (functions.count({function.abi.lo, function.abi.hi}) == 0) continue;
        amc::ir::LoweredFunction projected_function = function;
        projected_function.abi_index = UINT32_MAX;
        for (uint32_t i = 0; i < projected.functions.size(); ++i)
            if (projected.functions[i].signature == projected_function.abi) {
                projected_function.abi_index = i;
                break;
            }
        result.functions.push_back(std::move(projected_function));
    }
    for (const auto &contract : lowering.ownership)
        if (functions.count({contract.abi.lo, contract.abi.hi}) != 0) result.ownership.push_back(contract);
    for (const auto &record : lowering.exposed) {
        if (types.count({record.abi.lo, record.abi.hi}) == 0) continue;
        ir::LoweredExposedType projected_exposed = record;
        projected_exposed.methods.clear();
        for (const auto &method : record.methods)
            if (functions.count({method.abi.lo, method.abi.hi}) != 0) projected_exposed.methods.push_back(method);
        result.exposed.push_back(std::move(projected_exposed));
    }
    for (const auto &instance : lowering.templates)
        if (types.count({instance.abi_type.lo, instance.abi_type.hi}) != 0
            || functions.count({instance.abi_function.lo, instance.abi_function.hi}) != 0
            || types.count({instance.result.lo, instance.result.hi}) != 0
            || functions.count({instance.result.lo, instance.result.hi}) != 0)
            result.templates.push_back(instance);
    return result;
}

bool read_binary_string(const fs::path &path, std::string &out) {
    auto bytes = amc::support::read_binary_file(path.string());
    if (!bytes) return false;
    out.assign(bytes->begin(), bytes->end());
    return true;
}

bool read_text_string(const fs::path &path, std::string &out) {
    auto text = amc::support::read_text_file(path.string());
    if (!text) return false;
    out = std::move(*text);
    return true;
}

bool copy_file(const fs::path &from, const fs::path &to, std::string &error) {
    const std::error_code ec = llvm::sys::fs::copy_file(from.string(), to.string());
    if (ec) {
        error = "cannot copy frontend artifact: " + from.string() + " -> " + to.string() + ": " + ec.message();
        return false;
    }
    return true;
}

bool write_bytes(const fs::path &to, const std::string &bytes, std::string &error) {
    const llvm::ArrayRef<uint8_t> data(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    if (auto err = amc::support::write_binary_file(to.string(), data)) {
        error = "cannot write frontend artifact: " + to.string() + ": " + amc::support::error_message(std::move(err));
        return false;
    }
    return true;
}

}   // namespace

namespace {

llvm::cl::SubCommand build_subcommand("build", "Compile a .abic.toml configuration");
llvm::cl::opt<std::string> build_config("c", llvm::cl::desc("Configuration file"),
    llvm::cl::value_desc("file.abic.toml"), llvm::cl::cat(amc::support::cli_category()),
    llvm::cl::sub(build_subcommand));
llvm::cl::opt<std::string> build_config_positional(llvm::cl::Positional, llvm::cl::desc("[file.abic.toml]"),
    llvm::cl::cat(amc::support::cli_category()), llvm::cl::sub(build_subcommand));
llvm::cl::opt<std::string> build_build_dir("B", llvm::cl::desc("Build directory"), llvm::cl::value_desc("dir"),
    llvm::cl::cat(amc::support::cli_category()), llvm::cl::sub(build_subcommand));
llvm::cl::opt<std::string> build_cache_dir("cache", llvm::cl::desc("Instantiation cache directory"),
    llvm::cl::value_desc("dir"), llvm::cl::cat(amc::support::cli_category()), llvm::cl::sub(build_subcommand));
llvm::cl::opt<std::string> build_deps("deps", llvm::cl::desc("Comma-separated dependency files"),
    llvm::cl::value_desc("files"), llvm::cl::cat(amc::support::cli_category()), llvm::cl::sub(build_subcommand));

}   // namespace

int build_command(const fs::path &provider) {
    if (!build_config.empty() && !build_config_positional.empty())
        return usage_error("build accepts either -c <config> or one positional config");
    const fs::path config_path =
        !build_config.empty() ? fs::path(build_config.getValue()) : fs::path(build_config_positional.getValue());
    const fs::path build_dir = build_build_dir.empty() ? fs::path{} : fs::absolute(build_build_dir.getValue());
    fs::path cache_dir = build_cache_dir.empty() ? fs::path{} : fs::absolute(build_cache_dir.getValue());
    std::vector<std::string> cli_deps;
    {
        std::string list = build_deps;
        size_t start = 0;
        while (start <= list.size()) {
            const size_t comma = list.find(',', start);
            const std::string item = list.substr(start, comma == std::string::npos ? comma : comma - start);
            if (!item.empty()) cli_deps.push_back(item);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
    }
    if (config_path.empty()) return usage_error("build expects -c <file>.abic.toml");
    {
        try {
            const auto config = toml::parse_file(config_path.string());
            const auto *imports = config["import"].as_array();
            if (!imports || imports->size() != 1)
                return fail(
                    amc::ErrorCategory::CONFIG, "build", "MVP requires exactly one [[import]]", config_path.string());
            std::vector<amc::compilation::ExportSpec> exports;
            std::string error;
            if (!amc::compilation::parse_exports(config, exports, error))
                return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
            const auto *import_table = (*imports)[0].as_table();
            std::vector<std::string> import_symbols;
            if (import_table)
                if (const auto *symbols = (*import_table)["symbols"].as_array())
                    for (auto &&value : *symbols)
                        import_symbols.push_back(value.value_or(std::string{}));
            const std::string language =
                import_table ? import_table->get("language")->value_or(std::string("cpp")) : "cpp";
            const fs::path frontend = amc::compilation::provider_executable(provider, language);
            const fs::path base = build_dir.empty() ? fs::absolute(config_path).parent_path() : build_dir;
            // A build system may launch several `amc build` processes for the
            // same project. Keep every temporary artifact unique to this
            // process so they never clobber each other's frontend output.
            const fs::path temporary = base / ".amc" / ("frontend-" + amc::support::unique_process_suffix() + ".abix");
            const fs::path semantic_temporary = fs::path(temporary.string() + ".semantic");
            if (auto err = amc::support::make_directories(temporary.parent_path().string()))
                return fail(amc::ErrorCategory::IO, "build", "cannot create build directory", base.string(),
                    amc::support::error_message(std::move(err)));

            // M3.4: reuse a cached frontend artifact when every input that can
            // change it is identical. The source digest covers the declared
            // files and the optional `[cache].deps` / `--deps` list, so a header
            // whose change can alter the ABI must be declared as a dependency.
            if (cache_dir.empty())
                if (const auto *cache_table = config["cache"].as_table())
                    cache_dir = fs::absolute((*cache_table)["dir"].value_or(std::string{}));
            std::vector<std::string> dep_files = cli_deps;
            if (const auto *cache_table = config["cache"].as_table())
                if (const auto *deps = (*cache_table)["deps"].as_array())
                    for (auto &&value : *deps) {
                        const std::string dep = value.value_or("");
                        if (!dep.empty()) dep_files.push_back(dep);
                    }

            amc::lang::TargetSpec target_spec;
            if (import_table) target_spec.triple = (*import_table)["triple"].value_or("");
            if (target_spec.triple.empty() && language == "rust") target_spec.triple = amc::lang::default_rust_triple();
            if (const auto *target = config["target"].as_table()) {
                if (auto value = (*target)["pointer_bits"].value<int64_t>()) {
                    if (*value == 0)
                        target_spec.pointer_bits = amc::lang::PointerBits::Unspecified;
                    else if (*value == 64)
                        target_spec.pointer_bits = amc::lang::PointerBits::Bits64;
                    else
                        return fail(amc::ErrorCategory::CONFIG, "build",
                            "AMC supports 64-bit targets only; 32-bit and 16-bit platforms are not supported",
                            config_path.string());
                }
                if (auto value = (*target)["c_long_bits"].value<int64_t>()) {
                    if (*value == 0)
                        target_spec.c_long_bits = amc::lang::CLongBits::Unspecified;
                    else if (*value == 32)
                        target_spec.c_long_bits = amc::lang::CLongBits::Bits32;
                    else if (*value == 64)
                        target_spec.c_long_bits = amc::lang::CLongBits::Bits64;
                    else
                        return fail(amc::ErrorCategory::CONFIG, "build", "[[target]].c_long_bits must be 32 or 64",
                            config_path.string());
                }
            }
            amc::lang::TargetFacts target_facts;
            std::string target_error;
            if (!amc::lang::resolve_target_spec(target_spec, target_facts, target_error))
                return fail(amc::ErrorCategory::CONFIG, "build", target_error, config_path.string());

            amc::InstantiationBuildInputs cache_inputs;
            const bool use_cache = !cache_dir.empty();
            bool frontend_ran = true;
            amc::InstantiationCache cache(cache_dir.string());
            // Source files and dependencies are declared relative to the config,
            // not to the build output directory.
            const fs::path source_base = fs::absolute(config_path).parent_path();
            if (use_cache) {
                // The key identifies the project (declared inputs + flags +
                // target), not their contents: content changes are caught by
                // dependency verification, which covers the frontend's whole
                // include closure.
                std::string identity = language;
                identity.push_back('\x1f');
                if (import_table)
                    if (const auto *files = (*import_table)["files"].as_array())
                        for (auto &&value : *files) {
                            const std::string file = value.value_or("");
                            if (file.empty()) continue;
                            identity += (source_base / file).string();
                            identity.push_back('\n');
                        }
                if (import_table) {
                    const std::string db = (*import_table)["db"].value_or("");
                    if (!db.empty()) identity += (source_base / db).string();
                }
                for (const auto &dep : dep_files) {
                    identity += (source_base / dep).string();
                    identity.push_back('\n');
                }
                std::string flags_blob;
                if (import_table) {
                    if (const auto *flags = (*import_table)["flags"].as_array())
                        for (auto &&value : *flags) {
                            flags_blob += value.value_or("");
                            flags_blob.push_back('\n');
                        }
                    // The compiler target changes mangled symbols and layouts,
                    // so it must not share a cache entry with another target.
                    flags_blob += "target:";
                    flags_blob += target_spec.triple;
                    flags_blob.push_back('\n');
                }
                // The frontend emits only the declarations named by `symbols`,
                // so the list is part of the frontend artifact identity.
                for (const auto &symbol : import_symbols) {
                    flags_blob += "symbol:";
                    flags_blob += symbol;
                    flags_blob.push_back('\n');
                }
                // `[[ignore]]` decides whether the frontend fails closed on an
                // unsupported construct, so it is part of the cache key: an
                // entry produced with an acknowledgement must not be reused
                // after that acknowledgement is removed.
                if (const auto *ignores = config["ignore"].as_array())
                    for (auto &&entry : *ignores) {
                        flags_blob += "ignore:";
                        if (const auto *table = entry.as_table()) flags_blob += (*table)["declaration"].value_or("");
                        flags_blob.push_back('\n');
                    }
                uint32_t abix_arch_value = 0, abix_os_value = 0;
                if (!amc::lang::abix_arch(target_facts.arch, abix_arch_value)
                    || !amc::lang::abix_os(target_facts.os, abix_os_value))
                    return fail(amc::ErrorCategory::CONFIG, "build", "target cannot be encoded in an ABIX artifact",
                        config_path.string());
                cache_inputs.request.template_name = "amc.build";
                cache_inputs.request.arguments.push_back(language);
                cache_inputs.request.arch = abix_arch_value;
                cache_inputs.request.os = abix_os_value;
                cache_inputs.request.target_abi = static_cast<uint32_t>(target_facts.target_abi);
                cache_inputs.request.pointer_bits = static_cast<uint32_t>(target_facts.pointer_bits);
                cache_inputs.source_digest = amc::digest_text(identity, amc::digest_domain_source);
                cache_inputs.toolchain =
                    amc::digest_text(language + "\x1f" + provider.string(), amc::digest_domain_toolchain);
                cache_inputs.build_options =
                    amc::digest_text(flags_blob
                                         + "\x1f"
                                         + target_spec.triple
                                         + ":"
                                         + std::to_string(static_cast<uint32_t>(target_facts.c_long_bits)),
                        amc::digest_domain_options);
                // The payload is read (and digest-checked) once on the way out of
                // the cache, so the lookup itself skips re-hashing the entry. A
                // payload that fails that check means the entry is damaged: fall
                // back to running the frontend again instead of failing the build.
                const auto cached = cache.lookup(cache_inputs, amc::LookupOptions{false, false});
                cache.record_lookup(cached.status);
                if (cached.status == amc::CacheStatus::HIT) {
                    std::string bytes;
                    bool reusable = false;
                    for (const auto &artifact : cached.artifacts)
                        if (artifact.name == "frontend.abix") {
                            if (!cache.read_artifact(cached, artifact.name, bytes, error)) break;
                            if (!write_bytes(temporary, bytes, error))
                                return fail(amc::ErrorCategory::IO, "cache", error, config_path.string());
                            reusable = true;
                        }
                    if (reusable) {
                        frontend_ran = false;
                        for (const auto &artifact : cached.artifacts)
                            if (artifact.name == "frontend.abix.semantic") {
                                if (!cache.read_artifact(cached, artifact.name, bytes, error)) break;
                                if (!write_bytes(semantic_temporary, bytes, error))
                                    return fail(amc::ErrorCategory::IO, "cache", error, config_path.string());
                            }
                    }
                    error.clear();
                }
            }
            if (frontend_ran) {
                if (!amc::compilation::dispatch_provider(
                        frontend, amc::support::Capability::FRONTEND, config_path, temporary, error))
                    return fail(amc::ErrorCategory::PROVIDER, "frontend", error, config_path.string());
            }

            amc::ir::Module artifact;
            if (!amc::ir::load_artifact(temporary.string(), artifact, error))
                return fail(read_error_category(error), "read_artifact", error, temporary.string());
            amc::ABIModule full = std::move(artifact.abi);
            amc::semantic::SemanticModule semantic = std::move(artifact.semantic);
            full.package_name = config["package"]["name"].value_or("cpp");
            full.package_version = config["package"]["version"].value_or("");
            if (!amc::resolve_symbols(full, import_symbols, error))
                return fail(amc::ErrorCategory::VALIDATION, "symbols", error, config_path.string());
            if (!resolve_ownership(config, full, error))
                return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
            if (!resolve_contracts(config, full, error))
                return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
            if (!resolve_errors(config, full, semantic, error))
                return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
            if (!resolve_interfaces(config, full, error))
                return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
            amc::recompute_layout_hashes(full);

            // M4.2: read the frontend semantic sidecar, complete any missing ABI
            // links, run the lowering pass and emit `<artifact>.lowering` per
            // export. The lowering result is a contract, not a rewrite: the
            // artifact itself is unchanged.
            amc::semantic::synchronize_from_abi(full, semantic);
            attach_semantic_ownership(full, semantic);
            // A provider that does not write a semantic sidecar (the Rust
            // frontend today) still gets one: the synthesized links are the
            // input of the lowering pass and must be reproducible next to the
            // artifact.
            if (!amc::support::path_exists(semantic_temporary.string())
                && (!semantic.types.empty() || !semantic.functions.empty() || !semantic.records.empty())) {
                if (!amc::semantic::write_semantic_json(semantic, semantic_temporary.string(), error))
                    return fail(amc::ErrorCategory::IO, "semantic", error, semantic_temporary.string());
            }
            amc::ir::Module lowering_module;
            lowering_module.abi = full;
            lowering_module.semantic = std::move(semantic);
            amc::diagnostics::DiagnosticList lowering_diagnostics;
            if (!amc::pass::run_default_pipeline(lowering_module, lowering_diagnostics)) {
                std::string message = "pass pipeline failed";
                if (!lowering_diagnostics.empty()) message = lowering_diagnostics.front().message;
                return fail(amc::ErrorCategory::VALIDATION, "pass", message, config_path.string());
            }
            amc::ir::LoweringResult lowering = std::move(lowering_module.lowering);

            // ABIX-STD lowering: match each contracted instantiation against its
            // contract. Instantiation succeeded already (the frontend did it);
            // this decides whether the concrete type is the boundary entity
            // (direct), needs a thin adapter, or cannot be lowered (rejected).
            std::vector<std::pair<uint32_t, amc::Hash128>> canonical;   // kind -> direct canonical type
            if (const auto *instantiations = config["instantiate"].as_array()) {
                std::vector<amc::LoweringResult> results;
                for (auto &&entry : *instantiations) {
                    const auto *table = entry.as_table();
                    if (!table) continue;
                    const std::string contract = (*table)["contract"].value_or("");
                    // `purpose` is the design's name for the same thing.
                    const std::string purpose = (*table)["purpose"].value_or("");
                    const std::string selected_contract = contract.empty() ? purpose : contract;
                    if (selected_contract.empty()) continue;
                    const std::string as = (*table)["as"].value_or("");
                    amc::Hash128 type_id{};
                    bool found = false;
                    for (const auto &type : full.types)
                        if (type.name == as) {
                            type_id = type.id;
                            found = true;
                            break;
                        }
                    if (!found) {
                        error = "[[instantiate]] contract references an unknown concrete type: " + as;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    // Instantiation request identity: template + canonical args +
                    // target + frontend. Not the concrete ABI identity.
                    std::string request_key = (*table)["template"].value_or(std::string{}) + "\x1f";
                    if (const auto *args = (*table)["args"].as_array())
                        for (auto &&value : *args) {
                            request_key += value.value_or("");
                            request_key += ",";
                        }
                    request_key += "\x1f"
                                 + std::to_string(full.arch)
                                 + ":"
                                 + std::to_string(full.os)
                                 + ":"
                                 + std::to_string(full.target_abi)
                                 + ":"
                                 + std::to_string(full.pointer_bits);
                    full.instantiations.push_back({amc::hash_text(request_key, 0x494e5354), type_id});
                    const std::string element_name = (*table)["element"].value_or(std::string{});
                    amc::Hash128 element_id{};
                    if (!element_name.empty()) {
                        element_id = amc::find_type_id_by_spelling(full, element_name);
                        if (element_id == amc::Hash128{}) {
                            error = "[[instantiate]] element type not found: " + element_name;
                            return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                        }
                    }
                    const bool mutable_view = (*table)["mutable"].value_or(false);
                    amc::LoweringResult result;
                    if (selected_contract == "sequence-view" || selected_contract == "abix-std.sequence-view")
                        result = amc::evaluate_sequence_view(full, type_id, element_id, element_name, mutable_view);
                    else if (selected_contract == "string-view" || selected_contract == "abix-std.string-view")
                        result = amc::evaluate_string_view(full, type_id, element_id, element_name, mutable_view);
                    else if (selected_contract == "optional" || selected_contract == "abix-std.optional")
                        result = amc::evaluate_optional(full, type_id, element_id, element_name);
                    else if (selected_contract == "result" || selected_contract == "abix-std.result")
                        result = amc::evaluate_result(full, type_id, element_id, element_name);
                    else if (selected_contract == "callback" || selected_contract == "abix-std.callback")
                        result = amc::evaluate_callback(full, type_id);
                    else {
                        error = "unsupported ABIX-STD contract: " + selected_contract;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    if (result.status == static_cast<uint32_t>(amc::LoweringStatus::DIRECT)) {
                        bool replaced = false;
                        for (auto &entry2 : canonical)
                            if (entry2.first == result.kind) {
                                entry2.second = result.type_id;
                                replaced = true;
                            }
                        if (!replaced) canonical.emplace_back(result.kind, result.type_id);
                    }
                    results.push_back(result);
                }
                for (auto &result : results) {
                    if (result.status == static_cast<uint32_t>(amc::LoweringStatus::UNSUPPORTED)) {
                        error = "an instantiation does not satisfy its ABIX-STD contract";
                        return fail(amc::ErrorCategory::VALIDATION, "build", error, config_path.string());
                    }
                    if (result.status == static_cast<uint32_t>(amc::LoweringStatus::NEEDS_ADAPTER)) {
                        amc::Hash128 target{};
                        for (const auto &entry2 : canonical)
                            if (entry2.first == result.kind) target = entry2.second;
                        if (target == amc::Hash128{}) {
                            error = "an ABIX-STD adapter requires a direct canonical instantiation";
                            return fail(amc::ErrorCategory::VALIDATION, "build", error, config_path.string());
                        }
                        result.contract_type = target;
                    }
                    full.lowerings.push_back(result);
                }
            }
            // A declared native↔ABIX-STD parameter adaptation also lowers the
            // boundary type, so the artifact records the contract the thunk
            // marshals onto. The language frontend synthesized the boundary
            // type; here we only validate its layout.
            if (const auto *adapts = config["adapt"].as_array()) {
                for (auto &&entry : *adapts) {
                    const auto *table = entry.as_table();
                    if (!table) continue;
                    const std::string native = (*table)["native"].value_or("");
                    const std::string target = (*table)["target"].value_or("");
                    const std::string element_name = (*table)["element"].value_or("");
                    if (target.empty()) continue;
                    const amc::Hash128 type_id = amc::find_type_id_by_spelling(full, target);
                    if (type_id == amc::Hash128{}) continue;
                    amc::Hash128 element_id{};
                    std::string element_spelling;
                    if (!element_name.empty()) {
                        element_id = amc::find_type_id_by_spelling(full, element_name);
                        // The language frontend already matched the native
                        // element; only constrain the lowering when the
                        // spelling is a recorded ABI type.
                        if (!(element_id == amc::Hash128{})) element_spelling = element_name;
                    }
                    amc::LoweringResult result;
                    bool evaluated = true;
                    if (amc::support::is_owner_handle_name(target) && native == "Box") {
                        result = amc::evaluate_owner(full, type_id);
                    } else if (amc::support::is_owned_string_name(target) && (native == "String" || native == "&str")) {
                        result = amc::evaluate_owned_string(full, type_id);
                    } else if (amc::support::is_owned_span_name(target) && (native == "Vec" || native == "&[T]")) {
                        result = amc::evaluate_owned_span(full, type_id, element_id, element_spelling);
                    } else if (native == "String"
                               || native == "&str"
                               || native == "std::string"
                               || native == "std::string_view") {
                        result = amc::evaluate_string_view(full, type_id, element_id, element_spelling, false);
                    } else if (native == "Vec"
                               || native == "&[T]"
                               || native == "std::vector"
                               || native == "std::span") {
                        result = amc::evaluate_sequence_view(full, type_id, element_id, element_spelling, false);
                    } else if (native == "Option") {
                        result = amc::evaluate_optional(full, type_id, element_id, element_spelling);
                    } else {
                        evaluated = false;
                    }
                    if (!evaluated) continue;
                    if (result.status == static_cast<uint32_t>(amc::LoweringStatus::UNSUPPORTED)) {
                        error = "[[adapt]] target does not satisfy its ABIX-STD contract: " + target;
                        return fail(amc::ErrorCategory::VALIDATION, "build", error, config_path.string());
                    }
                    bool replaced = false;
                    for (auto &existing : full.lowerings) {
                        if (existing.type_id == result.type_id && existing.kind == result.kind) {
                            existing = result;
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) full.lowerings.push_back(result);
                }
            }

            // Container -> sequence-view adapters (for example a vector-like type
            // exposed through data()/size()). The container layout is not exposed.
            if (const auto *views = config["view"].as_array()) {
                for (auto &&entry : *views) {
                    const auto *table = entry.as_table();
                    if (!table) continue;
                    const std::string type_name = (*table)["type"].value_or("");
                    if (type_name.empty()) continue;
                    const amc::Hash128 source = amc::find_type_id_by_spelling(full, type_name);
                    if (source == amc::Hash128{}) {
                        error = "[[view]] references an unknown type: " + type_name;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    amc::Hash128 target{};
                    for (const auto &entry2 : canonical)
                        if (entry2.first == static_cast<uint32_t>(amc::LoweringKind::SEQUENCE_VIEW))
                            target = entry2.second;
                    if (target == amc::Hash128{}) {
                        error = "[[view]] needs a direct sequence-view instantiation to target";
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    const std::string data_name = (*table)["data_accessor"].value_or("");
                    const std::string size_name = (*table)["size_accessor"].value_or("");
                    amc::Hash128 data_signature{}, size_signature{};
                    for (const auto &function : full.functions) {
                        if (function.name == data_name) data_signature = function.signature;
                        if (function.name == size_name) size_signature = function.signature;
                    }
                    if (data_signature == amc::Hash128{} || size_signature == amc::Hash128{}) {
                        error = "[[view]] accessors not found: " + data_name + " / " + size_name;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    full.view_adapters.push_back({source, target, data_signature, size_signature});
                    amc::LoweringResult lowering;
                    lowering.type_id = source;
                    lowering.contract_type = target;
                    lowering.kind = static_cast<uint32_t>(amc::LoweringKind::SEQUENCE_VIEW);
                    lowering.status = static_cast<uint32_t>(amc::LoweringStatus::NEEDS_ADAPTER);
                    lowering.reason = static_cast<uint32_t>(amc::LoweringReason::LAYOUT);
                    full.lowerings.push_back(lowering);
                }
            }
            // Non-template contract types (for example a callback struct).
            if (const auto *types = config["contract-type"].as_array()) {
                for (auto &&entry : *types) {
                    const auto *table = entry.as_table();
                    if (!table) continue;
                    const std::string type_name = (*table)["type"].value_or("");
                    if (type_name.empty()) continue;
                    const std::string contract = (*table)["contract"].value_or("");
                    const amc::Hash128 source = amc::find_type_id_by_spelling(full, type_name);
                    if (source == amc::Hash128{}) {
                        error = "[[contract-type]] references an unknown type: " + type_name;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    const std::string element_name = (*table)["element"].value_or(std::string{});
                    amc::Hash128 element_id{};
                    if (!element_name.empty()) {
                        element_id = amc::find_type_id_by_spelling(full, element_name);
                        if (element_id == amc::Hash128{}) {
                            error = "[[contract-type]] element type not found: " + element_name;
                            return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                        }
                    }
                    const bool mutable_view = (*table)["mutable"].value_or(false);
                    amc::LoweringResult result;
                    if (contract == "callback" || contract == "abix-std.callback")
                        result = amc::evaluate_callback(full, source);
                    else if (contract == "opaque" || contract == "abix-std.opaque")
                        result = amc::evaluate_opaque(full, source);
                    else if (contract == "string-view" || contract == "abix-std.string-view")
                        result = amc::evaluate_string_view(full, source, element_id, element_name, mutable_view);
                    else if (contract == "sequence-view" || contract == "abix-std.sequence-view")
                        result = amc::evaluate_sequence_view(full, source, element_id, element_name, mutable_view);
                    else {
                        error = "unsupported ABIX-STD contract: " + contract;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    if (result.status == static_cast<uint32_t>(amc::LoweringStatus::UNSUPPORTED)) {
                        error = "a contract type does not satisfy its ABIX-STD contract";
                        return fail(amc::ErrorCategory::VALIDATION, "build", error, config_path.string());
                    }
                    full.lowerings.push_back(result);
                }
            }
            // Non-contiguous containers exposed as an iterable range.
            if (const auto *ranges = config["range"].as_array()) {
                for (auto &&entry : *ranges) {
                    const auto *table = entry.as_table();
                    if (!table) continue;
                    const std::string type_name = (*table)["type"].value_or("");
                    if (type_name.empty()) continue;
                    const amc::Hash128 source = amc::find_type_id_by_spelling(full, type_name);
                    if (source == amc::Hash128{}) {
                        error = "[[range]] references an unknown type: " + type_name;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    const std::string size_name = (*table)["size_accessor"].value_or("");
                    const std::string at_name = (*table)["at_accessor"].value_or("");
                    amc::Hash128 size_signature{}, at_signature{};
                    for (const auto &function : full.functions) {
                        if (function.name == size_name) size_signature = function.signature;
                        if (function.name == at_name) at_signature = function.signature;
                    }
                    if (size_signature == amc::Hash128{} || at_signature == amc::Hash128{}) {
                        error = "[[range]] accessors not found: " + size_name + " / " + at_name;
                        return fail(amc::ErrorCategory::CONFIG, "build", error, config_path.string());
                    }
                    full.range_adapters.push_back({source, size_signature, at_signature});
                    amc::LoweringResult lowering;
                    lowering.type_id = source;
                    lowering.contract_type = source;
                    lowering.kind = static_cast<uint32_t>(amc::LoweringKind::RANGE);
                    lowering.status = static_cast<uint32_t>(amc::LoweringStatus::NEEDS_ADAPTER);
                    lowering.reason = static_cast<uint32_t>(amc::LoweringReason::LAYOUT);
                    full.lowerings.push_back(lowering);
                }
            }
            for (const auto &spec : exports) {
                const fs::path output = spec.output.is_absolute() ? spec.output : base / spec.output;
                if (auto err = amc::support::make_directories(output.parent_path().string()))
                    return fail(amc::ErrorCategory::IO, "build", "cannot create export directory", output.string(),
                        amc::support::error_message(std::move(err)));
                amc::ABIModule projected;
                if (!amc::project_symbols(full, spec.symbols, projected, error))
                    return fail(amc::ErrorCategory::VALIDATION, "project_symbols", error, config_path.string());
                amc::ir::recompute_call_abi(projected);
                if (!amc::write_abix(projected, output.string(), error))
                    return fail(amc::ErrorCategory::IO, "write_abix", error, output.string());
                // AI-PM: emit the `.abix.meta` sidecar for symbol-server/CI indexing.
                if (!write_abix_meta(projected, output, error))
                    return fail(amc::ErrorCategory::IO, "write_abix_meta", error, output.string() + ".meta");
                // The semantic sidecar describes template declarations and
                // instances. It is not part of the ABI artifact, so it is
                // copied verbatim next to each exported artifact.
                if (amc::support::path_exists(semantic_temporary.string())
                    && !copy_file(semantic_temporary, fs::path(output.string() + ".semantic"), error))
                    return fail(amc::ErrorCategory::IO, "semantic", error, output.string() + ".semantic");
                // The lowered contract is sidecar data: backends consume it when
                // present and fall back to the ABI view when it is absent.
                const amc::ir::LoweringResult projected_lowering = project_lowering(lowering, projected);
                if (!amc::ir::write_lowering_json(projected_lowering, output.string() + ".lowering", error))
                    return fail(amc::ErrorCategory::IO, "lowering", error, output.string() + ".lowering");
            }
            // Populate the cache with the frontend artifact and its full
            // dependency closure, so a later build with unchanged inputs can
            // reuse it and any changed header invalidates it. The cache is
            // advisory: a store failure never fails the build.
            if (use_cache && frontend_ran) {
                std::vector<amc::CacheDependency> dependencies;
                const auto add_dependency = [&](const fs::path &path) {
                    const fs::path resolved = path.is_absolute() ? path : source_base / path;
                    std::string content;
                    if (!read_binary_string(resolved, content)) return;
                    dependencies.push_back({resolved.string(),
                        amc::digest_bytes(content.data(), content.size(), amc::digest_domain_dependency)});
                };
                if (import_table)
                    if (const auto *files = (*import_table)["files"].as_array())
                        for (auto &&value : *files) {
                            const std::string file = value.value_or("");
                            if (!file.empty()) add_dependency(file);
                        }
                for (const auto &dep : dep_files)
                    add_dependency(dep);
                std::string dep_text;
                if (read_text_string(fs::path(temporary.string() + ".d"), dep_text)) {
                    for (const auto &path : parse_makefile_dependencies(dep_text))
                        add_dependency(path);
                }
                std::string content;
                if (read_binary_string(temporary, content)) {
                    std::string store_error;
                    std::vector<std::pair<std::string, std::string>> artifacts{
                        {"frontend.abix", std::move(content)}
                    };
                    std::string semantic_content;
                    if (read_text_string(semantic_temporary, semantic_content))
                        artifacts.push_back({"frontend.abix.semantic", std::move(semantic_content)});
                    if (cache.store(cache_inputs, artifacts, dependencies, store_error)) cache.record_store();
                }
            }
            llvm::consumeError(amc::support::remove_path(temporary.string()));
            llvm::consumeError(amc::support::remove_path(temporary.string() + ".d"));
            llvm::consumeError(amc::support::remove_path(semantic_temporary.string()));
            return 0;
        } catch (const toml::parse_error &error) {
            return fail(amc::ErrorCategory::CONFIG, "build", std::string(error.description()), config_path.string());
        }
    }
}

}   // namespace skl::amc::compilation

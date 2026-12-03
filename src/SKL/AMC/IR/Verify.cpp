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
#include "SKL/AMC/IR/Verify.h"

#include "SKL/AMC/Core/Reflect.h"
#include "SKL/AMC/IR/Reflect.h"
#include "SKL/AMC/IR/CallAbi.h"
#include "SKL/AMC/Diagnostics/Error.h"

#include <map>
#include <set>
#include <utility>

#include <fmt/format.h>

namespace skl::amc {
namespace {

using TypeKey = std::pair<uint64_t, uint64_t>;

TypeKey key(Hash128 value) { return {value.lo, value.hi}; }

std::string hash_string(Hash128 value) {
    if (value == Hash128{}) return "0X0";
    return fmt::format("0X{:016x}{:016x}", value.hi, value.lo);
}

using TypeMap = std::map<TypeKey, const Type *>;
using FieldMap = std::map<TypeKey, std::vector<const Field *>>;
using FunctionMap = std::map<TypeKey, std::vector<const Function *>>;

TypeMap index_types(const ABIModule &module) {
    TypeMap map;
    for (const auto &type : module.types)
        map[key(type.id)] = &type;
    return map;
}

FieldMap index_fields(const ABIModule &module) {
    FieldMap map;
    for (const auto &field : module.fields)
        map[key(field.owner_type)].push_back(&field);
    return map;
}

FunctionMap index_functions(const ABIModule &module) {
    FunctionMap map;
    for (const auto &function : module.functions)
        map[key(function.owner_type)].push_back(&function);
    return map;
}

const Field *find_field(const std::vector<const Field *> &fields, const std::string &name) {
    for (const auto *field : fields)
        if (field->name == name) return field;
    return nullptr;
}

void add_change(VerifyResult &result, ChangeKind kind, std::string type, std::string name, std::string detail,
    bool binary_breaking = true) {
    result.consistent = false;
    if (binary_breaking) result.binary_compatible = false;
    result.changes.push_back({kind, std::move(type), std::move(name), std::move(detail)});
}

std::string validation_label(uint32_t mode) {
    if (mode == 0) return "none";
    if (mode == 2) return "debug";
    return "boundary";
}

std::string encoding_label(const Type &type) {
    if (type.string_encoding == string_encoding_absent) return "unspecified";
    const char *name = string_encoding_name(type.string_encoding);
    return name != nullptr ? name : fmt::to_string(type.string_encoding);
}

bool is_string_view_type(const Type &type) {
    return type.string_encoding != string_encoding_absent
        || type.name.rfind("abix_text_", 0) == 0
        || type.name.rfind("abix_str", 0) == 0
        || type.name.rfind("abix_owned_text_", 0) == 0
        || type.name.rfind("abix_owned_str", 0) == 0;
}

std::string type_family(const Type &type) {
    if (type.name.rfind("abix_owned_text_", 0) == 0) return "abix_owned_text";
    if (type.name.rfind("abix_text_", 0) == 0) return "abix_text";
    if (type.name.rfind("abix_owned_str", 0) == 0) return "abix_owned_str";
    if (type.name.rfind("abix_str_", 0) == 0) return "abix_str";
    return type.name;
}

bool signature_difference_is_encoding_only(const Function &contract, const Function &implementation,
    const TypeMap &contract_types, const TypeMap &implementation_types);

std::string layout_detail(const Type &contract, const Type &implementation) {
    return fmt::format("layout_hash {} -> {}, size {} -> {}, align {} -> {}", hash_string(contract.layout_hash),
        hash_string(implementation.layout_hash), contract.size, implementation.size, contract.align,
        implementation.align);
}

void compare_type(const Type &contract, const Type &implementation, const FieldMap &contract_fields,
    const FieldMap &implementation_fields, VerifyResult &result) {
    const bool same_layout = contract.layout_hash == implementation.layout_hash
                          && contract.size == implementation.size
                          && contract.align == implementation.align;
    if (!same_layout)
        add_change(result, ChangeKind::LAYOUT_CHANGED, contract.name, {}, layout_detail(contract, implementation));
    if (same_layout
        && (contract.string_encoding != implementation.string_encoding
            || contract.string_flags != implementation.string_flags)) {
        std::string detail = fmt::format("encoding {} -> {}; layout-compatible, semantically breaking",
            encoding_label(contract), encoding_label(implementation));
        if (contract.string_flags != implementation.string_flags)
            detail += fmt::format("; flags {} -> {}", contract.string_flags, implementation.string_flags);
        if (contract.name != implementation.name)
            detail += fmt::format("; type name {} -> {}", contract.name, implementation.name);
        add_change(result, ChangeKind::TYPE_ENCODING_CHANGED, contract.name, {}, std::move(detail),
            /*binary_breaking=*/false);
    }

    const auto &contract_owned =
        contract_fields.count(key(contract.id)) ? contract_fields.at(key(contract.id)) : std::vector<const Field *>{};
    const auto &implementation_owned = implementation_fields.count(key(implementation.id))
                                         ? implementation_fields.at(key(implementation.id))
                                         : std::vector<const Field *>{};

    for (const auto *field : contract_owned) {
        const Field *match = find_field(implementation_owned, field->name);
        if (!match) {
            add_change(result, ChangeKind::FIELD_REMOVED, contract.name, field->name, "field removed");
            continue;
        }
        if (match->offset != field->offset)
            add_change(result, ChangeKind::FIELD_OFFSET_CHANGED, contract.name, field->name,
                fmt::format("offset {} -> {}", field->offset, match->offset));
        if (!(match->type_id == field->type_id))
            add_change(result, ChangeKind::FIELD_TYPE_CHANGED, contract.name, field->name,
                fmt::format("type {} -> {}", hash_string(field->type_id), hash_string(match->type_id)));
    }
    for (const auto *field : implementation_owned)
        if (!find_field(contract_owned, field->name))
            add_change(result, ChangeKind::FIELD_ADDED, contract.name, field->name, "field added");
}

void compare_function(const Function &contract, const Function &match, const TypeMap &contract_types,
    const TypeMap &implementation_types, VerifyResult &result) {
    if (contract.calling_convention != match.calling_convention) {
        add_change(result, ChangeKind::CALLING_CONVENTION_CHANGED, match.name, match.name,
            fmt::format("calling convention {} -> {}", contract.calling_convention, match.calling_convention));
    }
    bool encoding_only = false;
    if (!(contract.signature == match.signature)) {
        encoding_only = signature_difference_is_encoding_only(contract, match, contract_types, implementation_types);
        if (!encoding_only) {
            add_change(result, ChangeKind::FUNCTION_SIGNATURE_CHANGED,
                match.owner_type == Hash128{} ? std::string{} : match.name, match.name,
                fmt::format("signature {} -> {}", hash_string(contract.signature), hash_string(match.signature)));
            return;
        }
    }
    const std::string contract_symbol = contract.symbol.empty() ? contract.name : contract.symbol;
    const std::string match_symbol = match.symbol.empty() ? match.name : match.symbol;
    if (contract_symbol != match_symbol) {
        add_change(result, ChangeKind::FUNCTION_SYMBOL_CHANGED,
            match.owner_type == Hash128{} ? std::string{} : match.name, match.name,
            fmt::format("link symbol {} -> {}", contract_symbol, match_symbol));
    }
    if (contract.params.size() != match.params.size()) {
        add_change(result, ChangeKind::FUNCTION_PARAMETER_CHANGED, {}, match.name,
            fmt::format("parameter count {} -> {}", contract.params.size(), match.params.size()));
        return;
    }
    if (encoding_only) return;
    for (size_t i = 0; i < contract.params.size(); ++i) {
        if (!(contract.params[i].type_id == match.params[i].type_id)) {
            add_change(result, ChangeKind::FUNCTION_PARAMETER_CHANGED, {}, match.name,
                fmt::format("parameter {} type {} -> {}", i, hash_string(contract.params[i].type_id),
                    hash_string(match.params[i].type_id)));
            return;
        }
    }
}

const Type *lookup_type(const TypeMap &types, Hash128 id) {
    const auto found = types.find(key(id));
    return found == types.end() ? nullptr : found->second;
}

bool same_type_layout(const TypeMap &contract_types, const TypeMap &implementation_types, Hash128 id) {
    const Type *before = lookup_type(contract_types, id);
    const Type *after = lookup_type(implementation_types, id);
    if (before == nullptr || after == nullptr) return true;
    return before->layout_hash.lo == after->layout_hash.lo && before->layout_hash.hi == after->layout_hash.hi;
}

// True when two TypeIDs name the same machine layout but a different
// type-level string contract. This is the `binary compatible, contract
// incompatible` case.
bool types_differ_only_by_encoding(const TypeMap &contract_types, const TypeMap &implementation_types,
    Hash128 contract_id, Hash128 implementation_id) {
    if (contract_id == implementation_id) return true;
    const Type *before = lookup_type(contract_types, contract_id);
    const Type *after = lookup_type(implementation_types, implementation_id);
    if (before == nullptr || after == nullptr) return false;
    if (!(before->layout_hash == after->layout_hash) || before->size != after->size || before->align != after->align)
        return false;
    if (before->string_encoding == after->string_encoding && before->string_flags == after->string_flags) return false;
    return before->string_encoding != string_encoding_absent || after->string_encoding != string_encoding_absent;
}

bool signature_difference_is_encoding_only(const Function &contract, const Function &implementation,
    const TypeMap &contract_types, const TypeMap &implementation_types) {
    if (contract.params.size() != implementation.params.size()) return false;
    if (!types_differ_only_by_encoding(
            contract_types, implementation_types, contract.return_type, implementation.return_type))
        return false;
    for (size_t i = 0; i < contract.params.size(); ++i)
        if (!types_differ_only_by_encoding(
                contract_types, implementation_types, contract.params[i].type_id, implementation.params[i].type_id))
            return false;
    return true;
}

// compare_call_abi runs once per function. Rebuilding the structural type
// table and the id -> index map on every call is quadratic in the module size,
// so keep them for the duration of one `verify_modules`.
struct CallAbiCache {
    bool built = false;
    ir::CallAbiTypeTable table;
    std::map<TypeKey, uint32_t> index;
};

void build_call_abi_cache(const ABIModule &module, CallAbiCache &cache) {
    if (cache.built) return;
    cache.table = ir::build_call_abi_types(module);
    for (uint32_t i = 0; i < module.types.size(); ++i)
        cache.index.emplace(key(module.types[i].id), i);
    cache.built = true;
}

ir::CallAbiSignature classify_cached(
    const ABIModule &module, const Function &function, ir::CallAbiTarget target, CallAbiCache &cache) {
    build_call_abi_cache(module, cache);
    const auto type_index = [&](Hash128 id) {
        const auto found = cache.index.find(key(id));
        return found == cache.index.end() ? UINT32_MAX : found->second;
    };
    std::vector<uint32_t> parameters;
    parameters.reserve(function.params.size());
    for (const auto &parameter : function.params)
        parameters.push_back(type_index(parameter.type_id));
    ir::CallAbiOptions options;
    options.has_this = (function.flags & function_has_this) != 0;
    options.variadic = (function.flags & function_variadic) != 0;
    ir::CallAbiTarget function_target;
    if (ir::call_abi_target_for_function(module, function, function_target)) target = function_target;
    return ir::classify_call(cache.table, target, type_index(function.return_type), parameters, options);
}

void compare_call_abi(const ABIModule &contract, const ABIModule &implementation, const Function &contract_function,
    const Function &implementation_function, const TypeMap &contract_types, const TypeMap &implementation_types,
    CallAbiCache &contract_cache, CallAbiCache &implementation_cache, VerifyResult &result) {
    // Signature/calling-convention/parameter differences are already reported
    // by compare_function. Layout drift is reported by compare_type. Only run
    // the call-ABI check when those inputs are identical, so the classifier is
    // an additional gate, not duplicate noise.
    if (!(contract_function.signature == implementation_function.signature)
        || contract_function.calling_convention != implementation_function.calling_convention
        || contract_function.params.size() != implementation_function.params.size()
        || !same_type_layout(contract_types, implementation_types, contract_function.return_type))
        return;
    for (size_t i = 0; i < contract_function.params.size(); ++i) {
        if (!(contract_function.params[i].type_id == implementation_function.params[i].type_id)
            || !same_type_layout(contract_types, implementation_types, contract_function.params[i].type_id))
            return;
    }
    const CallAbiRecord *before_record = ir::find_call_abi(contract, function_identity(contract_function));
    const CallAbiRecord *after_record = ir::find_call_abi(implementation, function_identity(implementation_function));
    if (before_record != nullptr && after_record != nullptr) {
        if (before_record->target != after_record->target
            || before_record->call_abi.lo != after_record->call_abi.lo
            || before_record->call_abi.hi != after_record->call_abi.hi) {
            add_change(result, ChangeKind::CALL_ABI_CHANGED,
                contract_function.owner_type == Hash128{} ? std::string{} : contract_function.name,
                contract_function.name,
                fmt::format(
                    "call ABI {} -> {}", hash_string(before_record->call_abi), hash_string(after_record->call_abi)));
        }
        return;
    }
    ir::CallAbiTarget target;
    if (!ir::call_abi_target_for_module(contract, target)) return;
    const ir::CallAbiSignature before = classify_cached(contract, contract_function, target, contract_cache);
    const ir::CallAbiSignature after =
        classify_cached(implementation, implementation_function, target, implementation_cache);
    const Hash128 before_hash = ir::call_abi_hash(before);
    const Hash128 after_hash = ir::call_abi_hash(after);
    if (before_hash.lo == after_hash.lo && before_hash.hi == after_hash.hi) return;
    add_change(result, ChangeKind::CALL_ABI_CHANGED,
        contract_function.owner_type == Hash128{} ? std::string{} : contract_function.name, contract_function.name,
        fmt::format("call ABI {} -> {}", hash_string(before_hash), hash_string(after_hash)));
}

std::string function_key(const Function &function) {
    return function.name + "#" + hash_string(function_identity(function)) + "#" + hash_string(function.owner_type);
}

std::string function_label(const Function &function) {
    const std::string symbol = function.symbol.empty() ? function.name : function.symbol;
    return fmt::format("{} [symbol {}, identity {}]", function.name, symbol, hash_string(function_identity(function)));
}

const char *ownership_mode_name(OwnershipMode mode) { return reflect::enum_name(mode, "unknown"); }

const char *status_source_name(StatusSource source) { return reflect::enum_name(source, "unknown"); }

struct InteractionEntry {
    std::string function;
    const OwnershipContract *contract = nullptr;
};

bool ownership_key(
    const ABIModule &module, const OwnershipContract &contract, std::string &key, std::string &function) {
    if (contract.target == OwnershipTarget::RETURN) {
        if (contract.target_index >= module.functions.size()) return false;
        function = module.functions[contract.target_index].name;
        key = function_key(module.functions[contract.target_index]) + ":return";
        return true;
    }
    uint32_t base = 0;
    for (const auto &candidate : module.functions) {
        const uint32_t count = static_cast<uint32_t>(candidate.params.size());
        if (contract.target_index < base + count) {
            function = candidate.name;
            key = function_key(candidate) + ":param:" + std::to_string(contract.target_index - base);
            return true;
        }
        base += count;
    }
    return false;
}

std::map<std::string, InteractionEntry> index_ownership(const ABIModule &module) {
    std::map<std::string, InteractionEntry> entries;
    for (const auto &contract : module.contracts) {
        std::string key;
        std::string function;
        if (!ownership_key(module, contract, key, function)) continue;
        entries[key] = InteractionEntry{std::move(function), &contract};
    }
    return entries;
}

struct ErrorEntry {
    std::string function;
    const ErrorContract *contract = nullptr;
};

std::map<std::string, ErrorEntry> index_errors(const ABIModule &module) {
    std::map<std::string, ErrorEntry> entries;
    for (const auto &contract : module.errors) {
        if (contract.function_index >= module.functions.size()) continue;
        const auto &function = module.functions[contract.function_index];
        entries[function_key(function) + ":error"] = ErrorEntry{function.name, &contract};
    }
    return entries;
}

void compare_contracts(const ABIModule &contract, const ABIModule &implementation, VerifyResult &result) {
    const auto contract_ownership = index_ownership(contract);
    const auto implementation_ownership = index_ownership(implementation);
    for (const auto &[key, entry] : contract_ownership) {
        const auto found = implementation_ownership.find(key);
        if (found == implementation_ownership.end()) {
            add_change(result, ChangeKind::OWNERSHIP_CHANGED, {}, entry.function, "ownership contract removed");
            continue;
        }
        const auto &before = *entry.contract;
        const auto &after = *found->second.contract;
        if (before.mode != after.mode || !(before.release == after.release) || before.flags != after.flags) {
            add_change(result, ChangeKind::OWNERSHIP_CHANGED, {}, entry.function,
                fmt::format("mode {} -> {}, release {} -> {}", ownership_mode_name(before.mode),
                    ownership_mode_name(after.mode), hash_string(before.release), hash_string(after.release)));
        }
    }
    for (const auto &[key, entry] : implementation_ownership)
        if (contract_ownership.find(key) == contract_ownership.end())
            add_change(result, ChangeKind::OWNERSHIP_CHANGED, {}, entry.function, "ownership contract added");

    const auto contract_errors = index_errors(contract);
    const auto implementation_errors = index_errors(implementation);
    for (const auto &[key, entry] : contract_errors) {
        const auto found = implementation_errors.find(key);
        if (found == implementation_errors.end()) {
            add_change(result, ChangeKind::ERROR_BOUNDARY_CHANGED, {}, entry.function, "error boundary removed");
            continue;
        }
        const auto &before = *entry.contract;
        const auto &after = *found->second.contract;
        if (before.status_source != after.status_source
            || before.status_parameter != after.status_parameter
            || before.success_value != after.success_value
            || before.value_parameter != after.value_parameter
            || before.domain != after.domain
            || before.condition != after.condition
            || before.flags != after.flags) {
            add_change(result, ChangeKind::ERROR_BOUNDARY_CHANGED, {}, entry.function,
                fmt::format("status {} -> {}, success {} -> {}, value parameter {} -> {}, domain {:#x} -> {:#x}, "
                            "condition {} -> {}",
                    status_source_name(before.status_source), status_source_name(after.status_source),
                    before.success_value, after.success_value, before.value_parameter, after.value_parameter,
                    before.domain, after.domain,
                    generic_condition_name(static_cast<GenericCondition>(before.condition)),
                    generic_condition_name(static_cast<GenericCondition>(after.condition))));
        }
    }
    for (const auto &[key, entry] : implementation_errors)
        if (contract_errors.find(key) == contract_errors.end())
            add_change(result, ChangeKind::ERROR_BOUNDARY_CHANGED, {}, entry.function, "error boundary added");
}

}   // namespace

std::map<TypeKey, const InterfaceRecord *> index_interfaces(const ABIModule &module) {
    std::map<TypeKey, const InterfaceRecord *> entries;
    for (const auto &record : module.interfaces)
        entries.emplace(key(record.id), &record);
    return entries;
}

const InterfaceMethod *find_interface_method(const ABIModule &module, const InterfaceRecord &record, uint32_t slot) {
    for (uint32_t i = 0; i < record.method_count; ++i) {
        const auto &method = module.interface_methods[record.method_begin + i];
        if (method.slot == slot) return &method;
    }
    return nullptr;
}

void compare_interfaces(const ABIModule &contract, const ABIModule &implementation, VerifyResult &result) {
    const auto contract_interfaces = index_interfaces(contract);
    const auto implementation_interfaces = index_interfaces(implementation);
    for (const auto &[id, record] : contract_interfaces) {
        const auto found = implementation_interfaces.find(id);
        if (found == implementation_interfaces.end()) {
            add_change(
                result, ChangeKind::INTERFACE_CHANGED, record->name, {}, "interface missing from implementation");
            continue;
        }
        if (record->version != found->second->version) {
            add_change(result, ChangeKind::INTERFACE_CHANGED, record->name, {},
                fmt::format("version {} -> {}", record->version, found->second->version));
        }
        if (record->method_count != found->second->method_count) {
            add_change(result, ChangeKind::INTERFACE_CHANGED, record->name, {},
                fmt::format("method count {} -> {}", record->method_count, found->second->method_count));
            continue;
        }
        for (uint32_t i = 0; i < record->method_count; ++i) {
            const auto &before = contract.interface_methods[record->method_begin + i];
            const auto *after = find_interface_method(implementation, *found->second, before.slot);
            if (after == nullptr || !(before.signature == after->signature)) {
                add_change(result, ChangeKind::INTERFACE_CHANGED, record->name, before.name,
                    after == nullptr ? "method slot missing" : "method signature changed");
            }
        }
    }
    for (const auto &[id, record] : implementation_interfaces)
        if (!contract_interfaces.count(id))
            add_change(result, ChangeKind::INTERFACE_CHANGED, record->name, {}, "interface added to implementation");
}

bool verify_modules(
    const ABIModule &contract, const ABIModule &implementation, VerifyResult &result, std::string &error) {
    (void)error;
    result = VerifyResult{};
    result.package = contract.package_name;
    result.consistent = true;
    if (contract.validation != implementation.validation) {
        add_change(result, ChangeKind::VALIDATION_CHANGED, {}, {},
            fmt::format("validation {} -> {}", validation_label(contract.validation),
                validation_label(implementation.validation)),
            /*binary_breaking=*/false);
    }

    const TypeMap contract_types = index_types(contract);
    const TypeMap implementation_types = index_types(implementation);
    const FieldMap contract_fields = index_fields(contract);
    const FieldMap implementation_fields = index_fields(implementation);
    const FunctionMap contract_functions = index_functions(contract);
    const FunctionMap implementation_functions = index_functions(implementation);
    CallAbiCache contract_call_abi;
    CallAbiCache implementation_call_abi;

    std::map<std::string, std::vector<const Type *>> implementation_by_name;
    for (const auto &type : implementation.types)
        implementation_by_name[type.name].push_back(&type);
    std::set<TypeKey> matched_implementation;
    const auto same_layout = [](const Type &a, const Type &b) {
        return a.layout_hash == b.layout_hash && a.size == b.size && a.align == b.align;
    };
    for (const auto &type : contract.types) {
        // Namespaces are diagnostic grouping, not ABI entities. They have no
        // layout or call-ABI meaning, so a namespace moving between artifacts
        // must not turn an encoding-only change into a binary break.
        if (type.kind == TypeKind::NAMESPACE) continue;
        const Type *match = nullptr;
        const auto exact = implementation_types.find(key(type.id));
        if (exact != implementation_types.end()) match = exact->second;
        if (match == nullptr) {
            const auto named = implementation_by_name.find(type.name);
            if (named != implementation_by_name.end())
                for (const auto *candidate : named->second)
                    if (!matched_implementation.count(key(candidate->id))) {
                        match = candidate;
                        break;
                    }
        }
        // An encoding change can change the type name (abix_text_gbk ->
        // abix_text_utf8). Pair by family first, then by the remaining
        // same-layout string view when it is unambiguous. Ambiguous
        // multi-encoding modules still report added/removed, which is safer
        // than pairing the wrong types.
        if (match == nullptr && is_string_view_type(type)) {
            std::vector<const Type *> family;
            std::vector<const Type *> layout;
            for (const auto &candidate : implementation.types) {
                if (matched_implementation.count(key(candidate.id))
                    || !is_string_view_type(candidate)
                    || !same_layout(type, candidate))
                    continue;
                layout.push_back(&candidate);
                if (type_family(candidate) == type_family(type)) family.push_back(&candidate);
            }
            if (family.size() == 1)
                match = family.front();
            else if (layout.size() == 1)
                match = layout.front();
        }
        if (match == nullptr) {
            add_change(result, ChangeKind::TYPE_REMOVED, type.name, {}, "type missing from implementation");
            continue;
        }
        matched_implementation.insert(key(match->id));
        compare_type(type, *match, contract_fields, implementation_fields, result);
    }
    for (const auto &type : implementation.types) {
        if (type.kind == TypeKind::NAMESPACE) continue;
        if (!matched_implementation.count(key(type.id)))
            add_change(result, ChangeKind::TYPE_ADDED, type.name, {}, "type not present in contract");
    }

    const auto compare_function_set = [&](const std::vector<const Function *> &contracts,
                                          const std::vector<const Function *> &matches, const std::string &owner_name) {
        // Group by source name first. A unique name keeps the old
        // "signature changed" diagnostic; a name shared by overloads is
        // matched by full function identity so each overload is compared
        // independently.
        std::map<std::string, std::vector<const Function *>> contract_by_name;
        std::map<std::string, std::vector<const Function *>> implementation_by_name;
        for (const auto *contract_function : contracts)
            contract_by_name[contract_function->name].push_back(contract_function);
        for (const auto *implementation_function : matches)
            implementation_by_name[implementation_function->name].push_back(implementation_function);

        std::set<const Function *> matched;
        for (const auto &[name, contract_group] : contract_by_name) {
            const auto found = implementation_by_name.find(name);
            const std::vector<const Function *> empty;
            const auto &implementation_group = found == implementation_by_name.end() ? empty : found->second;
            if (contract_group.size() == 1 && implementation_group.size() == 1) {
                compare_function(*contract_group.front(), *implementation_group.front(), contract_types,
                    implementation_types, result);
                compare_call_abi(contract, implementation, *contract_group.front(), *implementation_group.front(),
                    contract_types, implementation_types, contract_call_abi, implementation_call_abi, result);
                matched.insert(implementation_group.front());
                continue;
            }
            for (const auto *contract_function : contract_group) {
                const Function *match = nullptr;
                for (const auto *candidate : implementation_group)
                    if (function_identity(*contract_function) == function_identity(*candidate)) {
                        match = candidate;
                        break;
                    }
                if (match == nullptr) {
                    add_change(result, ChangeKind::FUNCTION_REMOVED, owner_name, contract_function->name,
                        "function removed: " + function_label(*contract_function));
                    continue;
                }
                compare_function(*contract_function, *match, contract_types, implementation_types, result);
                compare_call_abi(contract, implementation, *contract_function, *match, contract_types,
                    implementation_types, contract_call_abi, implementation_call_abi, result);
                matched.insert(match);
            }
        }
        for (const auto *implementation_function : matches)
            if (!matched.count(implementation_function))
                add_change(result, ChangeKind::FUNCTION_ADDED, owner_name, implementation_function->name,
                    "function added: " + function_label(*implementation_function));
    };

    // Compare every owner that appears in either module.
    std::map<TypeKey, std::string> owner_names;
    for (const auto &entry : contract_types)
        owner_names[entry.first] = entry.second->name;
    for (const auto &entry : implementation_types)
        owner_names.emplace(entry.first, entry.second->name);
    owner_names[key(Hash128{})] = "";

    for (const auto &entry : owner_names) {
        const auto contract_it = contract_functions.find(entry.first);
        const auto implementation_it = implementation_functions.find(entry.first);
        const std::vector<const Function *> empty;
        compare_function_set(contract_it == contract_functions.end() ? empty : contract_it->second,
            implementation_it == implementation_functions.end() ? empty : implementation_it->second, entry.second);
    }

    compare_contracts(contract, implementation, result);
    compare_interfaces(contract, implementation, result);

    return true;
}

std::string verify_result_to_text(const VerifyResult &result) {
    std::string out = fmt::format("verify: package={} status={} binary={}\n", result.package,
        result.consistent ? "consistent" : "drift", result.binary_compatible ? "compatible" : "incompatible");
    if (!result.contract_path.empty()) out += fmt::format("  contract: {}\n", result.contract_path);
    if (!result.implementation_path.empty()) out += fmt::format("  implementation: {}\n", result.implementation_path);
    for (const auto &change : result.changes) {
        out += fmt::format("  - {}", change_kind_name(change.kind));
        if (!change.type.empty()) out += fmt::format(" type={}", change.type);
        if (!change.name.empty()) out += fmt::format(" name={}", change.name);
        if (!change.detail.empty()) out += fmt::format(" ({})", change.detail);
        out += "\n";
    }
    return out;
}

std::string verify_result_to_json(const VerifyResult &result) {
    std::string out = fmt::format(
        "{{\"package\":\"{}\",\"contract\":\"{}\",\"implementation\":\"{}\",\"status\":\"{}\","
        "\"binary_compatible\":{},\"changes\":[",
        json_escape(result.package), json_escape(result.contract_path), json_escape(result.implementation_path),
        result.consistent ? "consistent" : "drift", result.binary_compatible ? "true" : "false");
    for (size_t i = 0; i < result.changes.size(); ++i) {
        const auto &change = result.changes[i];
        if (i) out += ",";
        out += fmt::format("{{\"kind\":\"{}\",\"type\":\"{}\",\"name\":\"{}\",\"detail\":\"{}\"}}",
            change_kind_name(change.kind), json_escape(change.type), json_escape(change.name),
            json_escape(change.detail));
    }
    out += "]}";
    return out;
}

std::string verify_report_to_text(const std::vector<VerifyResult> &results) {
    std::string out;
    for (const auto &result : results)
        out += verify_result_to_text(result);
    return out;
}

std::string verify_report_to_json(const std::vector<VerifyResult> &results, bool consistent) {
    bool binary_compatible = true;
    for (const auto &result : results)
        binary_compatible = binary_compatible && result.binary_compatible;
    std::string out =
        fmt::format("{{\"schema\":\"abix.verify/1\",\"consistent\":{},\"binary_compatible\":{},\"modules\":[",
            consistent ? "true" : "false", binary_compatible ? "true" : "false");
    for (size_t i = 0; i < results.size(); ++i) {
        if (i) out += ",";
        out += verify_result_to_json(results[i]);
    }
    out += "]}\n";
    return out;
}

}   // namespace skl::amc

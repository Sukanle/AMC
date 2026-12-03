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
#include "SKL/AMC/Frontend/Rust/Rust.h"

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/IR/CallAbi.h"
#include "SKL/AMC/Semantic/Identity.h"
#include "SKL/AMC/Semantic/Serialize.h"
#include "SKL/AMC/Semantic/Sync.h"
#include "SKL/AMC/Support/Json.h"
#include "SKL/AMC/Support/Owned.h"
#include "SKL/AMC/Support/OwnerLayout.h"

#include <algorithm>
#include <cctype>
#include <stdint.h>
#include <stdlib.h>
#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/LineIterator.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/raw_ostream.h>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fmt/format.h>

// Source-level Rust extractor.
//
// This is intentionally a *preliminary* frontend: it understands the subset of
// Rust that crosses an FFI boundary — `#[repr(C)]` structs/enums and
// `extern "C"` functions — and computes the C layout itself (the same layout
// rules the C++ frontend obtains from Clang). Generics, traits, lifetimes and
// bit-fields are out of scope; unsupported constructs are ignored rather than
// guessed at, per `LANGUAGE-PLUGIN.md`.
namespace skl::amc::lang::rust {
namespace {

constexpr uint64_t kTypeDomain = 0x54595045;   // "TYPE"

// Target facts the Rust layout fallback needs. Probe results are authoritative;
// these values are the minimum needed when the parser computes a layout without
// running rustc (Host == Target or cross-target after facts are known).
struct TargetFacts {
    uint32_t arch = 0;
    uint32_t os = 0;
    uint32_t target_abi = 0;
    uint32_t pointer_bits = 0;
    uint32_t endianness = 0;   // 0 unknown, 1 little, 2 big
    uint32_t pointer_size = 0;
    uint32_t c_long_size = 0;
};

struct HelperField {
    std::string name;
    std::string type;
    uint64_t offset = 0;
};

struct HelperType {
    std::string id;
    std::string name;
    std::string path;
    std::string kind;
    std::string underlying;
    std::vector<std::string> repr;
    uint64_t size = 0;
    uint32_t align = 1;
    bool generic = false;
    std::vector<HelperField> fields;
};

struct HelperFunction {
    std::string name;
    std::string path;
    std::string symbol;
    std::string abi;
    std::string visibility;
    std::string kind;
    std::string owner;
    std::string return_type;
    bool has_receiver = false;
    std::vector<HelperField> parameters;
};

// Facts imported from `amc.rust.semantic/1`. The helper is the semantic
// authority; the parser is the fallback when the helper is unavailable.
struct HelperDocument {
    bool loaded = false;
    std::vector<HelperType> types;
    std::vector<HelperFunction> functions;
    amc::Json root;
};

uint64_t json_uint(const amc::Json *value, uint64_t fallback = 0) {
    return value == nullptr ? fallback : static_cast<uint64_t>(value->as_number(static_cast<double>(fallback)));
}

void parse_helper_field(const amc::Json &value, HelperField &field) {
    if (const amc::Json *name = value.find("name")) field.name = name->as_string();
    if (const amc::Json *type = value.find("type")) field.type = type->as_string();
    field.offset = json_uint(value.find("offset"));
}

void parse_helper_document(const amc::Json &root, HelperDocument &document) {
    const amc::Json *types = root.find("types");
    if (types != nullptr && types->is_array()) {
        for (const amc::Json &entry : types->items()) {
            if (!entry.is_object()) continue;
            HelperType type;
            if (const amc::Json *value = entry.find("id")) type.id = value->as_string();
            if (const amc::Json *value = entry.find("name")) type.name = value->as_string();
            if (const amc::Json *value = entry.find("path")) type.path = value->as_string();
            if (const amc::Json *value = entry.find("kind")) type.kind = value->as_string();
            if (const amc::Json *value = entry.find("underlying")) type.underlying = value->as_string();
            if (const amc::Json *value = entry.find("size")) type.size = json_uint(value);
            if (const amc::Json *value = entry.find("align")) type.align = static_cast<uint32_t>(json_uint(value, 1));
            if (const amc::Json *value = entry.find("generic")) type.generic = value->as_bool();
            if (const amc::Json *value = entry.find("repr"); value != nullptr && value->is_array())
                for (const amc::Json &item : value->items())
                    type.repr.push_back(item.as_string());
            if (const amc::Json *value = entry.find("fields"); value != nullptr && value->is_array())
                for (const amc::Json &item : value->items()) {
                    HelperField field;
                    parse_helper_field(item, field);
                    type.fields.push_back(std::move(field));
                }
            if (!type.id.empty()) document.types.push_back(std::move(type));
        }
    }

    const amc::Json *functions = root.find("functions");
    if (functions != nullptr && functions->is_array()) {
        for (const amc::Json &entry : functions->items()) {
            if (!entry.is_object()) continue;
            HelperFunction function;
            if (const amc::Json *value = entry.find("name")) function.name = value->as_string();
            if (const amc::Json *value = entry.find("path")) function.path = value->as_string();
            if (const amc::Json *value = entry.find("symbol")) function.symbol = value->as_string();
            if (const amc::Json *value = entry.find("abi")) function.abi = value->as_string();
            if (const amc::Json *value = entry.find("visibility")) function.visibility = value->as_string();
            if (const amc::Json *value = entry.find("kind")) function.kind = value->as_string();
            if (const amc::Json *value = entry.find("owner")) function.owner = value->as_string();
            if (const amc::Json *value = entry.find("return_type")) function.return_type = value->as_string();
            if (const amc::Json *value = entry.find("has_receiver")) function.has_receiver = value->as_bool();
            if (const amc::Json *value = entry.find("parameters"); value != nullptr && value->is_array())
                for (const amc::Json &item : value->items()) {
                    HelperField field;
                    parse_helper_field(item, field);
                    function.parameters.push_back(std::move(field));
                }
            if (!function.name.empty()) document.functions.push_back(std::move(function));
        }
    }
    document.root = root;
    document.loaded = true;
}

std::vector<std::string> helper_strings(const amc::Json *array) {
    std::vector<std::string> out;
    if (array != nullptr && array->is_array())
        for (const amc::Json &item : array->items())
            out.push_back(item.as_string());
    return out;
}

std::vector<amc::semantic::RustGenericParam> helper_parameters(const amc::Json &value) {
    std::vector<amc::semantic::RustGenericParam> out;
    const amc::Json *array = value.find("parameters");
    if (array == nullptr || !array->is_array()) return out;
    for (const amc::Json &item : array->items()) {
        amc::semantic::RustGenericParam parameter;
        parameter.index = static_cast<uint32_t>(json_uint(item.find("index")));
        if (const amc::Json *field = item.find("name")) parameter.name = field->as_string();
        if (const amc::Json *field = item.find("kind")) parameter.kind = field->as_string();
        if (const amc::Json *field = item.find("default")) parameter.default_value = field->as_string();
        out.push_back(std::move(parameter));
    }
    return out;
}

amc::semantic::RustSemantic helper_rust_semantic(const HelperDocument &document) {
    amc::semantic::RustSemantic rust;
    if (!document.loaded) return rust;
    const amc::Json &root = document.root;

    if (const amc::Json *cargo = root.find("cargo"); cargo != nullptr && cargo->is_object()) {
        if (const amc::Json *field = cargo->find("package_id")) rust.cargo.package_id = field->as_string();
        if (const amc::Json *field = cargo->find("manifest_path")) rust.cargo.manifest_path = field->as_string();
        if (const amc::Json *field = cargo->find("workspace_root")) rust.cargo.workspace_root = field->as_string();
        if (const amc::Json *field = cargo->find("target_directory")) rust.cargo.target_directory = field->as_string();
        rust.cargo.workspace_members = helper_strings(cargo->find("workspace_members"));
        rust.cargo.default_members = helper_strings(cargo->find("default_members"));
        if (const amc::Json *dependencies = cargo->find("dependencies");
            dependencies != nullptr && dependencies->is_array()) {
            for (const amc::Json &value : dependencies->items()) {
                amc::semantic::RustCargoDependency dependency;
                if (const amc::Json *field = value.find("name")) dependency.name = field->as_string();
                if (const amc::Json *field = value.find("requirement")) dependency.requirement = field->as_string();
                if (const amc::Json *field = value.find("kind")) dependency.kind = field->as_string();
                if (const amc::Json *field = value.find("path")) dependency.path = field->as_string();
                if (const amc::Json *field = value.find("optional")) dependency.optional = field->as_bool();
                rust.cargo.dependencies.push_back(std::move(dependency));
            }
        }
    }

    if (const amc::Json *generics = root.find("generics"); generics != nullptr && generics->is_array()) {
        for (const amc::Json &value : generics->items()) {
            amc::semantic::RustGeneric generic;
            if (const amc::Json *field = value.find("id")) generic.id = field->as_string();
            if (const amc::Json *field = value.find("name")) generic.name = field->as_string();
            if (const amc::Json *field = value.find("path")) generic.path = field->as_string();
            if (const amc::Json *field = value.find("kind")) generic.kind = field->as_string();
            generic.params = helper_parameters(value);
            generic.where_clause = helper_strings(value.find("where_clause"));
            generic.instances = helper_strings(value.find("instances"));
            rust.generics.push_back(std::move(generic));
        }
    }

    if (const amc::Json *traits = root.find("traits"); traits != nullptr && traits->is_array()) {
        for (const amc::Json &value : traits->items()) {
            amc::semantic::RustTrait trait;
            if (const amc::Json *field = value.find("id")) trait.id = field->as_string();
            if (const amc::Json *field = value.find("name")) trait.name = field->as_string();
            if (const amc::Json *field = value.find("path")) trait.path = field->as_string();
            if (const amc::Json *field = value.find("kind")) trait.kind = field->as_string();
            if (const amc::Json *field = value.find("self_type")) trait.self_type = field->as_string();
            if (const amc::Json *field = value.find("trait")) trait.trait_ref = field->as_string();
            if (const amc::Json *field = value.find("negative")) trait.negative = field->as_bool();
            trait.params = helper_parameters(value);
            trait.where_clause = helper_strings(value.find("where_clause"));
            trait.supertraits = helper_strings(value.find("supertraits"));
            if (const amc::Json *associated = value.find("associated_types");
                associated != nullptr && associated->is_array()) {
                for (const amc::Json &item : associated->items()) {
                    amc::semantic::RustAssociatedType entry;
                    if (const amc::Json *field = item.find("name")) entry.name = field->as_string();
                    if (const amc::Json *field = item.find("kind")) entry.kind = field->as_string();
                    if (const amc::Json *field = item.find("value")) entry.value = field->as_string();
                    entry.bounds = helper_strings(item.find("bounds"));
                    trait.associated_types.push_back(std::move(entry));
                }
            }
            if (const amc::Json *methods = value.find("methods"); methods != nullptr && methods->is_array()) {
                for (const amc::Json &item : methods->items()) {
                    amc::semantic::RustTraitMethod method;
                    if (const amc::Json *field = item.find("name")) method.name = field->as_string();
                    if (const amc::Json *field = item.find("path")) method.path = field->as_string();
                    if (const amc::Json *field = item.find("abi")) method.abi = field->as_string();
                    if (const amc::Json *field = item.find("return_type")) method.return_type = field->as_string();
                    if (const amc::Json *field = item.find("has_receiver")) method.has_receiver = field->as_bool();
                    if (const amc::Json *field = item.find("required")) method.required = field->as_bool();
                    if (const amc::Json *parameters = item.find("parameters");
                        parameters != nullptr && parameters->is_array()) {
                        for (const amc::Json &parameter : parameters->items()) {
                            amc::semantic::RustTraitParameter entry;
                            if (const amc::Json *field = parameter.find("name")) entry.name = field->as_string();
                            if (const amc::Json *field = parameter.find("type")) entry.type = field->as_string();
                            method.params.push_back(std::move(entry));
                        }
                    }
                    trait.methods.push_back(std::move(method));
                }
            }
            rust.traits.push_back(std::move(trait));
        }
    }

    if (const amc::Json *errors = root.find("errors"); errors != nullptr && errors->is_array()) {
        for (const amc::Json &value : errors->items()) {
            amc::semantic::RustError error;
            if (const amc::Json *field = value.find("id")) error.id = field->as_string();
            if (const amc::Json *field = value.find("name")) error.name = field->as_string();
            if (const amc::Json *field = value.find("path")) error.path = field->as_string();
            if (const amc::Json *field = value.find("kind")) error.kind = field->as_string();
            if (const amc::Json *variants = value.find("variants"); variants != nullptr && variants->is_array()) {
                for (const amc::Json &item : variants->items()) {
                    amc::semantic::RustErrorVar variant;
                    if (const amc::Json *field = item.find("name")) variant.name = field->as_string();
                    if (const amc::Json *field = item.find("discriminant")) variant.discriminant = field->as_string();
                    if (const amc::Json *field = item.find("payload")) variant.payload = field->as_string();
                    error.variants.push_back(std::move(variant));
                }
            }
            error.functions = helper_strings(value.find("functions"));
            rust.errors.push_back(std::move(error));
        }
    }

    if (const amc::Json *lifetimes = root.find("lifetimes"); lifetimes != nullptr && lifetimes->is_array()) {
        for (const amc::Json &value : lifetimes->items()) {
            amc::semantic::RustLifetime lifetime;
            if (const amc::Json *field = value.find("owner")) lifetime.owner = field->as_string();
            if (const amc::Json *field = value.find("name")) lifetime.name = field->as_string();
            if (const amc::Json *field = value.find("kind")) lifetime.kind = field->as_string();
            lifetime.bounds = helper_strings(value.find("bounds"));
            rust.lifetimes.push_back(std::move(lifetime));
        }
    }

    if (const amc::Json *objects = root.find("trait_objects"); objects != nullptr && objects->is_array()) {
        for (const amc::Json &value : objects->items()) {
            amc::semantic::RustTraitObj object;
            if (const amc::Json *field = value.find("owner")) object.owner = field->as_string();
            if (const amc::Json *field = value.find("context")) object.context = field->as_string();
            if (const amc::Json *field = value.find("type")) object.type = field->as_string();
            object.traits = helper_strings(value.find("traits"));
            rust.trait_objects.push_back(std::move(object));
        }
    }

    if (const amc::Json *functions = root.find("async_functions"); functions != nullptr && functions->is_array()) {
        for (const amc::Json &value : functions->items()) {
            amc::semantic::RustAsyncFunc function;
            if (const amc::Json *field = value.find("id")) function.id = field->as_string();
            if (const amc::Json *field = value.find("path")) function.path = field->as_string();
            if (const amc::Json *field = value.find("name")) function.name = field->as_string();
            if (const amc::Json *field = value.find("return_type")) function.return_type = field->as_string();
            rust.async_functions.push_back(std::move(function));
        }
    }

    if (const amc::Json *containers = root.find("containers"); containers != nullptr && containers->is_array()) {
        for (const amc::Json &value : containers->items()) {
            amc::semantic::RustContainer container;
            if (const amc::Json *field = value.find("owner")) container.owner = field->as_string();
            if (const amc::Json *field = value.find("context")) container.context = field->as_string();
            if (const amc::Json *field = value.find("type")) container.type = field->as_string();
            if (const amc::Json *field = value.find("container")) container.container = field->as_string();
            if (const amc::Json *field = value.find("element")) container.element = field->as_string();
            rust.containers.push_back(std::move(container));
        }
    }
    return rust;
}

bool target_facts_from(const amc::lang::TargetFacts &facts, TargetFacts &target, std::string &error) {
    uint32_t arch = 0, os = 0;
    if (!amc::lang::abix_arch(facts.arch, arch) || !amc::lang::abix_os(facts.os, os)) {
        error = "target facts cannot be encoded in an ABIX artifact";
        return false;
    }
    target.arch = arch;
    target.os = os;
    target.target_abi = static_cast<uint32_t>(facts.target_abi);
    target.pointer_bits = static_cast<uint32_t>(facts.pointer_bits);
    target.endianness = static_cast<uint32_t>(facts.endianness);
    target.pointer_size = target.pointer_bits / 8;
    target.c_long_size = static_cast<uint32_t>(facts.c_long_bits) / 8;
    if (target.c_long_size != 4 && target.c_long_size != 8) {
        error = "Rust frontend only supports 32/64-bit c_long";
        return false;
    }
    return true;
}

// Keep the first few diagnostic lines a tool wrote to stderr. rustc errors are
// already multi-line and actionable, so preserve them instead of collapsing the
// failure to an exit status.
std::string summarize_tool_output(llvm::StringRef path) {
    auto buffer = llvm::MemoryBuffer::getFile(path);
    if (!buffer) return {};
    std::string summary;
    unsigned lines = 0;
    for (llvm::line_iterator it((*buffer)->getMemBufferRef()), end; it != end && lines < 10; ++it) {
        const llvm::StringRef line = it->rtrim();
        if (line.empty()) continue;
        if (!summary.empty()) summary += '\n';
        summary += line.str();
        ++lines;
        if (summary.size() > 2'000) {
            summary += "\n...";
            break;
        }
    }
    return summary;
}

// Run the optional v0.4.0 rustc helper and use its target facts. The helper is
// an independent process: AMC never links rustc or reads its internal types.
bool query_rust_helper(amc::lang::Config &config, const amc::lang::TargetFacts &expected, llvm::StringRef base,
    HelperDocument &document, std::string &error, bool &fatal) {
    fatal = false;
    if (config.rust_helper.empty()) return true;
    if (config.files.empty()) {
        error = "[rust] helper requires at least one source file";
        return false;
    }

    llvm::SmallString<256> helper(config.rust_helper);
    if (llvm::sys::path::is_relative(helper)) {
        llvm::SmallString<256> resolved(base);
        llvm::sys::path::append(resolved, helper);
        helper = std::move(resolved);
    }
    llvm::SmallString<256> source(config.files.front());
    if (llvm::sys::path::is_relative(source)) {
        llvm::SmallString<256> resolved(base);
        llvm::sys::path::append(resolved, source);
        source = std::move(resolved);
    }

    llvm::SmallString<64> temporary;
    if (const std::error_code ec = llvm::sys::fs::createTemporaryFile("amc-rust-semantic", "json", temporary)) {
        error = "cannot create rust helper output: " + ec.message();
        return false;
    }
    const std::string crate = llvm::sys::path::stem(source).str();
    const std::string edition = config.rust_edition.empty() ? "2021" : config.rust_edition;
    if (edition != "2015" && edition != "2018" && edition != "2021" && edition != "2024") {
        error = "[rust] edition must be 2015, 2018, 2021 or 2024";
        fatal = true;
        return false;
    }
    llvm::SmallVector<llvm::StringRef, 10> args;
    args.push_back(helper.str());
    args.push_back("--crate-name");
    args.push_back(crate);
    args.push_back("--edition");
    args.push_back(edition);
    args.push_back("--source");
    args.push_back(source.str());
    args.push_back("--output");
    args.push_back(temporary.str());

    std::string feature_list;
    for (const std::string &feature : config.rust_features) {
        if (!feature_list.empty()) feature_list += ',';
        feature_list += feature;
    }
    std::vector<std::string> instance_specs;
    instance_specs.reserve(config.instantiations.size());
    for (const auto &instantiation : config.instantiations) {
        std::string spec = instantiation.template_name + "=";
        for (size_t i = 0; i < instantiation.args.size(); ++i) {
            if (i != 0) spec += ',';
            spec += instantiation.args[i];
        }
        instance_specs.push_back(std::move(spec));
    }

    llvm::SmallVector<llvm::StringRef, 16> helper_args(args.begin(), args.end());
    llvm::SmallString<256> manifest_path;
    if (!config.rust_manifest.empty()) {
        manifest_path = config.rust_manifest;
        if (llvm::sys::path::is_relative(manifest_path)) {
            llvm::SmallString<256> resolved(base);
            llvm::sys::path::append(resolved, manifest_path);
            manifest_path = std::move(resolved);
        }
        helper_args.push_back("--manifest-path");
        helper_args.push_back(manifest_path.str());
    }
    if (!config.target.triple.empty()) {
        helper_args.push_back("--target");
        helper_args.push_back(config.target.triple);
    }
    if (!feature_list.empty()) {
        helper_args.push_back("--features");
        helper_args.push_back(feature_list);
    }
    for (const std::string &spec : instance_specs) {
        helper_args.push_back("--instantiate");
        helper_args.push_back(spec);
    }

    llvm::SmallString<64> diagnostics;
    if (const std::error_code ec = llvm::sys::fs::createTemporaryFile("amc-rust-helper", "log", diagnostics)) {
        llvm::sys::fs::remove(temporary);
        error = "cannot create rust helper diagnostics: " + ec.message();
        return false;
    }
    std::optional<llvm::StringRef> redirects[3];
    redirects[2] = diagnostics.str();
    std::string exec_error;
    const int status = llvm::sys::ExecuteAndWait(helper.str(), helper_args, std::nullopt, redirects, 0, 0, &exec_error);
    if (status != 0) {
        const std::string details = summarize_tool_output(diagnostics);
        llvm::sys::fs::remove(diagnostics);
        llvm::sys::fs::remove(temporary);
        error = "rust helper failed";
        if (!exec_error.empty()) {
            error += ": " + exec_error;
            return false;
        }
        // The helper ran but rejected the source: this is a real build error, not
        // an optional-helper fallback situation.
        fatal = true;
        error += " with status " + std::to_string(status);
        if (!details.empty()) error += "\n" + details;
        return false;
    }
    llvm::sys::fs::remove(diagnostics);

    auto buffer = llvm::MemoryBuffer::getFile(temporary);
    llvm::sys::fs::remove(temporary);
    if (!buffer) {
        error = "cannot read rust helper output";
        fatal = true;
        return false;
    }
    amc::Json root;
    std::string parse_error;
    if (!amc::parse_json((*buffer)->getBuffer(), root, parse_error)) {
        error = "invalid rust helper JSON: " + parse_error;
        fatal = true;
        return false;
    }
    const amc::Json *schema = root.find("schema");
    if (schema == nullptr || schema->as_string() != "amc.rust.semantic/1") {
        error = "rust helper schema mismatch";
        fatal = true;
        return false;
    }
    parse_helper_document(root, document);
    const amc::Json *target = root.find("target");
    if (target == nullptr || !target->is_object()) {
        error = "rust helper output has no target object";
        fatal = true;
        return false;
    }
    const auto number = [&](const char *key) -> int {
        const amc::Json *value = target->find(key);
        return value == nullptr ? -1 : static_cast<int>(value->as_number(-1));
    };
    const int pointer_bits = number("pointer_bits");
    if (pointer_bits != 16 && pointer_bits != 32 && pointer_bits != 64) {
        error = "rust helper target pointer_bits is invalid";
        fatal = true;
        return false;
    }
    const amc::Json *endianness = target->find("endianness");
    const std::string endianness_text = endianness == nullptr ? std::string{} : endianness->as_string();
    const uint32_t endianness_value = endianness_text == "little" ? 1u : (endianness_text == "big" ? 2u : 0u);
    if (endianness_value == 0) {
        error = "rust helper target endianness is invalid";
        fatal = true;
        return false;
    }
    const int c_long_bits = number("c_long_bits");
    if (c_long_bits != 32 && c_long_bits != 64) {
        error = "rust helper target c_long_bits is invalid";
        fatal = true;
        return false;
    }

    // A conflicting target is not a fallback situation: continuing would mix
    // the helper's facts with a different target and produce a layout that
    // matches neither. The helper must agree with the facts derived from the
    // import triple.
    if (static_cast<uint32_t>(pointer_bits) != static_cast<uint32_t>(expected.pointer_bits)) {
        error = fmt::format("rust helper pointer_bits={} does not match target triple `{}` ({} bits)", pointer_bits,
            config.target.triple, static_cast<uint32_t>(expected.pointer_bits));
        fatal = true;
        return false;
    }
    if (endianness_value != static_cast<uint32_t>(expected.endianness)) {
        error = "rust helper endianness does not match the target triple";
        fatal = true;
        return false;
    }
    if (static_cast<uint32_t>(c_long_bits) != static_cast<uint32_t>(expected.c_long_bits)) {
        error = fmt::format("rust helper c_long_bits={} does not match target triple `{}` ({} bits)", c_long_bits,
            config.target.triple, static_cast<uint32_t>(expected.c_long_bits));
        fatal = true;
        return false;
    }
    return true;
}

enum class Tok {
    IDENT,
    NUMBER,
    STRING,
    PUNCT,
    END,
};

struct Token {
    Tok kind = Tok::END;
    std::string text;
};

bool is_ident_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool is_ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

std::vector<Token> lex(const std::string &source) {
    std::vector<Token> tokens;
    const size_t n = source.size();
    size_t i = 0;
    while (i < n) {
        const char c = source[i];
        if (std::isspace(static_cast<unsigned char>(c))) {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && source[i + 1] == '/') {
            while (i < n && source[i] != '\n')
                ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && source[i + 1] == '*') {
            int depth = 1;
            i += 2;
            while (i < n && depth > 0) {
                if (source[i] == '/' && i + 1 < n && source[i + 1] == '*') {
                    ++depth;
                    i += 2;
                } else if (source[i] == '*' && i + 1 < n && source[i + 1] == '/') {
                    --depth;
                    i += 2;
                } else {
                    ++i;
                }
            }
            continue;
        }
        if (c == '"') {
            size_t j = i + 1;
            std::string value;
            while (j < n && source[j] != '"') {
                if (source[j] == '\\' && j + 1 < n) {
                    value += source[j + 1];
                    j += 2;
                } else {
                    value += source[j++];
                }
            }
            tokens.push_back({Tok::STRING, value});
            i = j < n ? j + 1 : j;
            continue;
        }
        if (c == '\'') {
            // Character literal (`'a'`, `'\n'`) vs. lifetime (`'a`).
            if (i + 2 < n && (source[i + 1] == '\\' || source[i + 2] == '\'')) {
                size_t j = i + 1;
                while (j < n && source[j] != '\'') {
                    if (source[j] == '\\') ++j;
                    ++j;
                }
                i = j < n ? j + 1 : j;
            } else {
                size_t j = i + 1;
                while (j < n && is_ident_char(source[j]))
                    ++j;
                i = j;
            }
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i;
            while (j < n && is_ident_char(source[j]))
                ++j;
            tokens.push_back({Tok::IDENT, source.substr(i, j - i)});
            i = j;
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            size_t j = i;
            while (j < n && (is_ident_char(source[j]) || source[j] == '.'))
                ++j;
            tokens.push_back({Tok::NUMBER, source.substr(i, j - i)});
            i = j;
            continue;
        }
        if (i + 1 < n) {
            const std::string two = source.substr(i, 2);
            if (two == "::" || two == "->" || two == "=>") {
                tokens.push_back({Tok::PUNCT, two});
                i += 2;
                continue;
            }
        }
        tokens.push_back({Tok::PUNCT, std::string(1, c)});
        ++i;
    }
    tokens.push_back({Tok::END, {}});
    return tokens;
}

struct RawField {
    std::string name;
    std::vector<std::string> type;
};

struct RawItem {
    enum class Kind {
        RECORD,
        ENUM,
        ALIAS,
        UNION,
    } kind = Kind::RECORD;
    std::string name;
    std::vector<RawField> fields;
    uint32_t align_override = 0;
    uint32_t packed_align = 0;
    bool transparent = false;
    uint32_t enum_size = 4;
    // When set, the layout comes from the rustc helper instead of being
    // recomputed from source tokens.
    bool explicit_layout = false;
    uint64_t explicit_size = 0;
    uint32_t explicit_align = 0;
    std::vector<uint64_t> explicit_offsets;
};

struct RawFunction {
    std::string name;
    std::string symbol;   // #[export_name] / #[link_name], empty = name
    std::vector<RawField> parameters;
    std::vector<std::string> return_type;
    bool extern_c = true;
    bool has_receiver = false;
    bool is_unsafe = false;
};

// Spell a parsed Rust type for the generated wrapper source. The parser keeps
// tokens without whitespace, so pointers and references need explicit spacing
// (`*const RustBuffer`, `&mut T`).
std::string sanitize_ident(const std::string &name) {
    std::string out;
    for (const char c : name)
        out += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out[0]))) out.insert(out.begin(), '_');
    return out;
}

std::string spell_type(const std::vector<std::string> &tokens) {
    std::string out;
    for (const std::string &token : tokens) {
        const bool tight = token == ","
                        || token == ">"
                        || token == "]"
                        || token == ")"
                        || token == ";"
                        || out.empty()
                        || out.back() == '('
                        || out.back() == '['
                        || out.back() == '*'
                        || out.back() == '&'
                        || out.back() == '\'';
        if (!tight) out += ' ';
        out += token;
    }
    return out;
}

enum class ContainerKind {
    NONE,
    STRING,
    VEC,
    OPTION,
    BOX,
};

struct ContainerType {
    ContainerKind kind = ContainerKind::NONE;
    std::string element;     // compact element spelling, e.g. "i32"
    bool borrowed = false;   // &str / &[T] instead of an owned value
};

std::string compact_tokens(const std::vector<std::string> &tokens) {
    std::string out;
    for (const std::string &token : tokens)
        out += token;
    return out;
}

ContainerType detect_container(const std::vector<std::string> &tokens) {
    if (tokens.size() == 1 && tokens[0] == "String") return {ContainerKind::STRING, {}, false};
    if (tokens.size() == 2 && tokens[0] == "&" && tokens[1] == "str") return {ContainerKind::STRING, {}, true};
    if (tokens.size() == 3 && tokens[0] == "&" && tokens[1] == "mut" && tokens[2] == "str")
        return {ContainerKind::STRING, {}, true};
    if (tokens.size() >= 4 && tokens[1] == "<" && tokens.back() == ">") {
        ContainerKind kind = ContainerKind::NONE;
        if (tokens[0] == "Vec")
            kind = ContainerKind::VEC;
        else if (tokens[0] == "Option")
            kind = ContainerKind::OPTION;
        else if (tokens[0] == "Box")
            kind = ContainerKind::BOX;
        if (kind != ContainerKind::NONE) {
            const std::vector<std::string> inner(tokens.begin() + 2, tokens.end() - 1);
            return {kind, compact_tokens(inner), false};
        }
    }
    if (tokens.size() >= 4 && tokens[0] == "&" && tokens[1] == "[" && tokens.back() == "]") {
        const std::vector<std::string> inner(tokens.begin() + 2, tokens.end() - 1);
        return {ContainerKind::VEC, compact_tokens(inner), true};
    }
    return {};
}

bool adapt_borrowed(const std::string &native) { return native == "&str" || native == "&[T]"; }

ContainerKind adapt_kind(const std::string &native) {
    if (native == "String" || native == "&str" || native == "rust.string") return ContainerKind::STRING;
    if (native == "Vec" || native == "&[T]" || native == "rust.vec") return ContainerKind::VEC;
    if (native == "Option" || native == "rust.option") return ContainerKind::OPTION;
    if (native == "Box" || native == "rust.box") return ContainerKind::BOX;
    return ContainerKind::NONE;
}

bool type_name_matches(const std::string &declared, const std::string &element) {
    if (declared == element) return true;
    const std::string suffix = "::" + declared;
    return element.size() > suffix.size()
        && element.compare(element.size() - suffix.size(), suffix.size(), suffix) == 0;
}

const amc::lang::OwnedDecl *find_owned(const amc::lang::Config &config, const std::string &type) {
    for (const auto &owned : config.owned)
        if (type_name_matches(owned.type, type)) return &owned;
    return nullptr;
}

const amc::lang::ContractDecl *find_contract(const amc::lang::Config &config, const std::string &function) {
    for (const auto &contract : config.contracts)
        if (contract.function == function) return &contract;
    return nullptr;
}

std::string compact_spelling(const std::string &text) {
    std::string out;
    for (const Token &token : lex(text))
        if (token.kind != Tok::END) out += token.text;
    return out;
}

const amc::lang::AdaptDecl *find_adapt(const ContainerType &type, const std::vector<amc::lang::AdaptDecl> &adapts,
    bool return_position, bool owned_view_parameter = false) {
    for (const auto &adapt : adapts) {
        if (adapt_kind(adapt.native) != type.kind) continue;
        if (adapt_borrowed(adapt.native) != type.borrowed) continue;
        if (!adapt.element.empty() && compact_spelling(adapt.element) != type.element) continue;
        const bool owned_view =
            amc::support::is_owned_string_name(adapt.target) || amc::support::is_owned_span_name(adapt.target);
        if (return_position) {
            // Owned returns must use an owned view; borrowed views would dangle.
            if ((type.kind == ContainerKind::STRING || type.kind == ContainerKind::VEC) && !owned_view) continue;
        } else if (owned_view_parameter) {
            // A parameter declared `owned-view` consumes the caller's boundary;
            // a borrowed view would leave the allocation unreleased or dangle.
            if (!owned_view) continue;
        } else if (owned_view) {
            // Owned views are only selected by return position or an explicit
            // `[[contract]] params[i] = "owned-view"` declaration.
            continue;
        }
        return &adapt;
    }
    return nullptr;
}

std::vector<std::string> tokens_of(const std::string &text) {
    std::vector<std::string> out;
    for (const Token &token : lex(text))
        if (token.kind != Tok::END) out.push_back(token.text);
    return out;
}

bool fat_pointer_element(const std::string &element) { return element.rfind("dyn", 0) == 0; }

std::string pointer_pointee(const std::vector<std::string> &tokens) {
    size_t index = 1;
    while (index < tokens.size() && (tokens[index] == "mut" || tokens[index] == "const"))
        ++index;
    return compact_tokens(std::vector<std::string>(tokens.begin() + static_cast<std::ptrdiff_t>(index), tokens.end()));
}

bool ensure_container_boundary(std::vector<RawItem> &items, std::unordered_map<std::string, bool> &seen,
    const std::string &target, ContainerKind kind, const std::string &element, std::string &error) {
    (void)error;
    if (target.empty() || kind == ContainerKind::NONE || kind == ContainerKind::BOX) return true;
    if (seen.find(target) != seen.end()) return true;

    if (fat_pointer_element(element)) {
        error = "container elements cannot be trait objects (dyn Trait)";
        return false;
    }
    RawItem item;
    item.name = target;
    item.kind = RawItem::Kind::RECORD;
    if (kind == ContainerKind::STRING) {
        item.fields.push_back({"data", tokens_of("*const u8")});
        item.fields.push_back({"len", tokens_of("u64")});
        item.fields.push_back({"encoding", tokens_of("u32")});
        item.fields.push_back({"flags", tokens_of("u32")});
    } else if (kind == ContainerKind::VEC) {
        item.fields.push_back({"data", tokens_of("*const " + element)});
        item.fields.push_back({"len", tokens_of("u64")});
    } else {
        item.fields.push_back({"discriminant", tokens_of("u32")});
        item.fields.push_back({"reserved", tokens_of("u32")});
        item.fields.push_back({"value", tokens_of(element)});
    }
    seen.emplace(target, true);
    items.push_back(std::move(item));
    return true;
}

std::string container_boundary_definition(const std::string &target, ContainerKind kind, const std::string &element) {
    const std::string element_type = element.empty() ? "u8" : element;
    if (kind == ContainerKind::STRING) {
        return fmt::format(
            "#[repr(C)]\n#[allow(non_camel_case_types)]\npub struct {} {{\n"
            "    pub data: *const u8,\n    pub len: u64,\n    pub encoding: u32,\n    pub flags: u32,\n}}\n\n",
            target);
    }
    if (kind == ContainerKind::VEC) {
        return fmt::format(
            "#[repr(C)]\n#[allow(non_camel_case_types)]\npub struct {} {{\n"
            "    pub data: *const {},\n    pub len: u64,\n}}\n\n",
            target, element_type);
    }
    if (kind == ContainerKind::OPTION) {
        return fmt::format(
            "#[repr(C)]\n#[allow(non_camel_case_types)]\npub struct {} {{\n"
            "    pub discriminant: u32,\n    pub reserved: u32,\n    pub value: core::mem::MaybeUninit<{}>,\n}}\n\n",
            target, element_type);
    }
    return {};
}

bool owner_handle_target(const std::string &target) { return amc::support::is_owner_handle_name(target); }

bool owned_string_target(const std::string &target) { return amc::support::is_owned_string_name(target); }

bool owned_span_target(const std::string &target) { return amc::support::is_owned_span_name(target); }

std::string owned_string_view_name(const std::string &target) {
    const std::string text_prefix = "abix_owned_text_";
    if (target.rfind(text_prefix, 0) == 0) return "abix_text_" + target.substr(text_prefix.size());
    if (target.rfind("abix_owned_str", 0) != 0) return "abix_str";
    return "abix_str" + target.substr(std::string("abix_owned_str").size());
}

std::string owned_span_view_name(const std::string &target) {
    if (target.rfind("abix_owned_span_", 0) != 0) return "abix_span";
    return "abix_span_" + target.substr(std::string("abix_owned_span_").size());
}

bool ensure_owner_handle_item(std::vector<RawItem> &items, std::unordered_map<std::string, bool> &seen,
    const std::string &target, uint32_t pointer_size) {
    if (seen.find(target) != seen.end()) return true;
    const auto layout = amc::support::owner_handle_layout(pointer_size);
    RawItem item;
    item.name = target;
    item.kind = RawItem::Kind::RECORD;
    item.explicit_layout = true;
    item.explicit_size = layout.size;
    item.explicit_align = layout.align;
    item.explicit_offsets = {layout.object, layout.mode, layout.flags, layout.destroy, layout.module_instance};
    item.fields.push_back({"object", tokens_of("*mut void")});
    item.fields.push_back({"mode", tokens_of("u32")});
    item.fields.push_back({"flags", tokens_of("u32")});
    item.fields.push_back({"destroy", tokens_of("*mut void")});
    item.fields.push_back({"module_instance", tokens_of("u64")});
    seen.emplace(target, true);
    items.push_back(std::move(item));
    return true;
}

bool ensure_owned_string_item(std::vector<RawItem> &items, std::unordered_map<std::string, bool> &seen,
    const std::string &target, uint32_t pointer_size, std::string &error) {
    if (seen.find(target) != seen.end()) return true;
    const std::string view = owned_string_view_name(target);
    if (!ensure_container_boundary(items, seen, view, ContainerKind::STRING, "", error)) return false;
    if (!ensure_owner_handle_item(items, seen, "abix_owner_handle", pointer_size)) return false;
    const uint32_t view_size = pointer_size == 8 ? 24 : 20;
    const uint32_t owner_size = amc::support::owner_handle_layout(pointer_size).size;
    RawItem item;
    item.name = target;
    item.kind = RawItem::Kind::RECORD;
    item.explicit_layout = true;
    item.explicit_size = view_size + owner_size;
    item.explicit_align = amc::support::owner_handle_layout(pointer_size).align;
    item.explicit_offsets = {0, view_size};
    item.fields.push_back({"view", tokens_of(view)});
    item.fields.push_back({"owner", tokens_of("abix_owner_handle")});
    seen.emplace(target, true);
    items.push_back(std::move(item));
    return true;
}

bool ensure_owned_span_item(std::vector<RawItem> &items, std::unordered_map<std::string, bool> &seen,
    const std::string &target, const std::string &element, uint32_t pointer_size, std::string &error) {
    if (seen.find(target) != seen.end()) return true;
    const std::string view = owned_span_view_name(target);
    if (!ensure_container_boundary(items, seen, view, ContainerKind::VEC, element, error)) return false;
    if (!ensure_owner_handle_item(items, seen, "abix_owner_handle", pointer_size)) return false;
    const uint32_t view_size = pointer_size == 8 ? 16 : 12;
    const uint32_t owner_size = amc::support::owner_handle_layout(pointer_size).size;
    RawItem item;
    item.name = target;
    item.kind = RawItem::Kind::RECORD;
    item.explicit_layout = true;
    item.explicit_size = view_size + owner_size;
    item.explicit_align = amc::support::owner_handle_layout(pointer_size).align;
    item.explicit_offsets = {0, view_size};
    item.fields.push_back({"view", tokens_of(view)});
    item.fields.push_back({"owner", tokens_of("abix_owner_handle")});
    seen.emplace(target, true);
    items.push_back(std::move(item));
    return true;
}

std::string owner_handle_definition(const std::string &name) {
    return fmt::format(
        "#[repr(C)]\n#[allow(non_camel_case_types)]\npub struct {} {{\n"
        "    pub object: *mut core::ffi::c_void,\n"
        "    pub mode: u32,\n"
        "    pub flags: u32,\n"
        "    pub destroy: Option<unsafe extern \"C\" fn(*mut core::ffi::c_void)>,\n"
        "    pub module_instance: u64,\n}}\n\n",
        name);
}

std::string owned_view_definition(const std::string &target, const std::string &view) {
    return fmt::format(
        "#[repr(C)]\n#[allow(non_camel_case_types)]\npub struct {} {{\n"
        "    pub view: {},\n    pub owner: abix_owner_handle,\n}}\n\n",
        target, view);
}

std::string owner_destroyer_name(const std::string &payload) {
    return "__amc_owner_destroy_" + sanitize_ident(payload);
}

std::string owner_destroyer_definition(const std::string &payload) {
    // A panic in the payload Drop must not unwind across the C ABI. Catch it
    // here; the handle is already consumed, so a panicking destructor leaks the
    // allocation instead of aborting the process.
    return fmt::format(
        "#[allow(non_snake_case)]\nunsafe extern \"C\" fn {}(object: *mut core::ffi::c_void) {{\n"
        "    if object.is_null() {{ return; }}\n"
        "    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {{\n"
        "        drop(Box::from_raw(object as *mut {}));\n"
        "    }}));\n}}\n\n",
        owner_destroyer_name(payload), payload);
}

std::string owned_string_destroyer_definition() {
    return "unsafe extern \"C\" fn __amc_owned_str_destroy(object: *mut core::ffi::c_void) {\n"
           "    if object.is_null() { return; }\n"
           "    let header = core::mem::size_of::<usize>() * 2;\n"
           "    let base = (object as *mut u8).sub(header);\n"
           "    let len = *(base as *const usize);\n"
           "    let total = *((base as *const usize).add(1));\n"
           "    let _ = len;\n"
           "    std::alloc::dealloc(base, core::alloc::Layout::from_size_align_unchecked(total, 1));\n"
           "}\n\n";
}

std::string owned_span_destroyer_name(const std::string &element) {
    return "__amc_owned_span_" + sanitize_ident(element) + "_destroy";
}

std::string owned_span_destroyer_definition(const std::string &element) {
    return fmt::format(
        "unsafe extern \"C\" fn {}(object: *mut core::ffi::c_void) {{\n"
        "    if object.is_null() {{ return; }}\n"
        "    let align = core::mem::align_of::<{}>();\n"
        "    let header = (2 * core::mem::size_of::<usize>() + align - 1) / align * align;\n"
        "    let base = (object as *mut u8).sub(header);\n"
        "    let len = *(base as *const usize);\n"
        "    let total = *((base as *const usize).add(1));\n"
        "    let data = object as *mut {};\n"
        "    for i in 0..len {{ core::ptr::drop_in_place(data.add(i)); }}\n"
        "    std::alloc::dealloc(base, core::alloc::Layout::from_size_align_unchecked(total, align));\n"
        "}}\n\n",
        owned_span_destroyer_name(element), element, element);
}

std::string container_release_expression(const std::string &var, const std::string &owner_expr) {
    return fmt::format(
        "if let Some(__amc_destroy) = {1}.destroy {{ "
        "if ({1}.mode == 1 || {1}.mode == 2) && !{1}.object.is_null() {{ "
        "unsafe {{ __amc_destroy({1}.object) }} }} }}",
        var, owner_expr);
}

std::string container_adapter_expression(
    const amc::lang::AdaptDecl &adapt, ContainerKind kind, const std::string &var) {
    if (kind == ContainerKind::STRING) {
        if (amc::support::is_owned_string_name(adapt.target)) {
            return fmt::format(
                "{{ let __amc_view = unsafe {{ core::slice::from_raw_parts({0}.view.data, {0}.view.len as usize) }}; "
                "let __amc_value = String::from_utf8_lossy(__amc_view).into_owned(); {1} __amc_value }}",
                var, container_release_expression(var, var + ".owner"));
        }
        if (adapt.native == "String" || adapt.native == "rust.string")
            return fmt::format(
                "String::from_utf8_lossy(unsafe {{ core::slice::from_raw_parts({}.data, {}.len as usize) }}"
                ").into_owned()",
                var, var);
        return fmt::format(
            "unsafe {{ core::str::from_utf8_unchecked(core::slice::from_raw_parts({}.data, {}.len as usize)) }}", var,
            var);
    }
    if (kind == ContainerKind::VEC) {
        if (amc::support::is_owned_span_name(adapt.target)) {
            return fmt::format(
                "{{ let __amc_view = unsafe {{ core::slice::from_raw_parts({0}.view.data, {0}.view.len as usize) }}; "
                "let __amc_value = __amc_view.to_vec(); {1} __amc_value }}",
                var, container_release_expression(var, var + ".owner"));
        }
        if (adapt.native == "&[T]")
            return fmt::format("unsafe {{ core::slice::from_raw_parts({}.data, {}.len as usize) }}", var, var);
        return fmt::format("unsafe {{ core::slice::from_raw_parts({}.data, {}.len as usize) }}.to_vec()", var, var);
    }
    if (kind == ContainerKind::OPTION) {
        return fmt::format(
            "if {0}.discriminant == 1 {{ Some(unsafe {{ {0}.value.assume_init() }}) }} else {{ None }}", var);
    }
    if (kind == ContainerKind::BOX) return fmt::format("unsafe {{ Box::from_raw({}) }}", var);
    return var;
}

struct Attrs {
    bool repr_c = false;
    uint32_t packed_align = 0;
    bool transparent = false;
    uint32_t align = 0;
    uint32_t int_size = 0;
    // `#[export_name = "..."]` on a definition and `#[link_name = "..."]` on an
    // extern declaration both override the source name as the linker symbol.
    std::string export_name;
    std::string link_name;
};

class Parser {
public:
    explicit Parser(std::vector<Token> tokens)
        : tokens_(std::move(tokens)) {}

    bool ok() const { return ok_; }
    const std::string &error() const { return error_; }
    std::vector<RawItem> &items() { return items_; }
    std::vector<RawFunction> &functions() { return functions_; }

    void parse() {
        while (!at_end() && ok_)
            parse_item();
    }

private:
    std::vector<Token> tokens_;
    size_t position_ = 0;
    bool ok_ = true;
    std::string error_;
    std::vector<RawItem> items_;
    std::vector<RawFunction> functions_;

    const Token &peek(size_t offset = 0) const {
        static const Token end{Tok::END, {}};
        return position_ + offset < tokens_.size() ? tokens_[position_ + offset] : end;
    }
    bool at_end() const { return peek().kind == Tok::END; }
    bool check(const char *text, size_t offset = 0) const { return peek(offset).text == text; }
    bool check_kind(Tok kind) const { return peek().kind == kind; }
    void advance() {
        if (!at_end()) ++position_;
    }
    bool accept(const char *text) {
        if (check(text)) {
            advance();
            return true;
        }
        return false;
    }
    bool expect(const char *text, const char *context) {
        if (accept(text)) return true;
        fail(fmt::format("expected '{}' {}", text, context));
        return false;
    }
    void fail(const std::string &message) {
        if (!ok_) return;
        ok_ = false;
        error_ = message;
    }

    void skip_balanced(const char *open, const char *close) {
        if (!accept(open)) return;
        int depth = 1;
        while (!at_end() && depth > 0) {
            if (check(open))
                ++depth;
            else if (check(close))
                --depth;
            advance();
        }
    }

    // Collect a type expression up to (but excluding) a top-level stop token.
    std::vector<std::string> collect_type(const std::vector<const char *> &stops) {
        std::vector<std::string> out;
        int depth = 0;
        while (!at_end()) {
            const Token &token = peek();
            if (depth == 0) {
                bool stop = false;
                for (const char *s : stops)
                    if (token.text == s) stop = true;
                if (stop) break;
            }
            if (token.kind == Tok::PUNCT) {
                if (token.text == "<" || token.text == "[" || token.text == "(") {
                    ++depth;
                } else if (token.text == ">" || token.text == "]" || token.text == ")") {
                    if (depth == 0) break;
                    --depth;
                }
            }
            out.push_back(token.text);
            advance();
        }
        return out;
    }

    std::string join(const std::vector<std::string> &parts) {
        std::string out;
        for (const auto &part : parts)
            out += part;
        return out;
    }

    Attrs parse_attributes() {
        Attrs attrs;
        while (check("#")) {
            advance();
            if (!accept("[")) {
                fail("malformed attribute");
                return attrs;
            }
            std::vector<std::string> inner;
            int depth = 1;
            while (!at_end() && depth > 0) {
                if (check("["))
                    ++depth;
                else if (check("]"))
                    --depth;
                if (depth == 0) break;
                inner.push_back(peek().text);
                advance();
            }
            expect("]", "to close attribute");
            if (!inner.empty() && inner[0] == "repr") {
                attrs.repr_c = true;
                for (size_t i = 0; i < inner.size(); ++i) {
                    if (inner[i] == "transparent") attrs.transparent = true;
                    if (inner[i] == "packed") {
                        attrs.packed_align = 1;
                        if (i + 2 < inner.size() && inner[i + 1] == "(") {
                            try {
                                attrs.packed_align = static_cast<uint32_t>(std::stoul(inner[i + 2]));
                            } catch (...) {
                                attrs.packed_align = 1;
                            }
                        }
                    }
                    if (inner[i] == "align" && i + 2 < inner.size()) {
                        try {
                            attrs.align = static_cast<uint32_t>(std::stoul(inner[i + 2]));
                        } catch (...) {
                            attrs.align = 0;
                        }
                    }
                    if (inner[i] == "u8")
                        attrs.int_size = 1;
                    else if (inner[i] == "u16" || inner[i] == "i16")
                        attrs.int_size = 2;
                    else if (inner[i] == "u32" || inner[i] == "i32")
                        attrs.int_size = 4;
                    else if (inner[i] == "u64" || inner[i] == "i64")
                        attrs.int_size = 8;
                }
            }
            // Attribute names may be wrapped in `unsafe(...)` in edition 2024,
            // so scan the token list rather than assuming index zero.
            for (size_t i = 0; i + 2 < inner.size(); ++i) {
                if (inner[i + 1] != "=") continue;
                if (inner[i] == "export_name")
                    attrs.export_name = inner[i + 2];
                else if (inner[i] == "link_name")
                    attrs.link_name = inner[i + 2];
            }
        }
        return attrs;
    }

    void skip_visibility() {
        if (accept("pub")) {
            if (check("(")) skip_balanced("(", ")");
        }
    }

    void parse_item() {
        Attrs attrs = parse_attributes();
        if (!ok_) return;
        skip_visibility();
        bool is_unsafe = false;
        while (check("unsafe") || check("const") || check("async")) {
            if (check("unsafe")) is_unsafe = true;
            advance();
        }

        if (accept("struct")) {
            parse_struct(attrs);
            return;
        }
        if (accept("union")) {
            parse_union(attrs);
            return;
        }
        if (accept("enum")) {
            parse_enum(attrs);
            return;
        }
        if (accept("type")) {
            parse_alias();
            return;
        }
        if (accept("extern")) {
            parse_extern(attrs);
            return;
        }
        if (accept("fn")) {
            parse_function(false, is_unsafe, attrs);
            return;
        }
        // Unrecognised item (module, impl, use, macro, ...): skip one token.
        advance();
    }

    void parse_generics_if_any() {
        if (check("<")) skip_balanced("<", ">");
    }

    void parse_struct(const Attrs &attrs) {
        if (!check_kind(Tok::IDENT)) {
            fail("struct name expected");
            return;
        }
        RawItem item;
        item.kind = RawItem::Kind::RECORD;
        item.name = peek().text;
        item.align_override = attrs.align;
        item.packed_align = attrs.packed_align;
        item.transparent = attrs.transparent;
        // Only `#[repr(...)]` types have a defined ABI; a default-layout Rust
        // struct must never be recorded (its field order/offsets are unstable).
        const bool accepted = attrs.repr_c;
        advance();
        parse_generics_if_any();
        if (accept(";")) {   // unit struct
            if (accepted) items_.push_back(std::move(item));
            return;
        }
        if (accept("(")) {   // tuple struct
            uint32_t index = 0;
            while (!at_end() && !check(")")) {
                parse_attributes();
                RawField field;
                field.name = fmt::format("field{}", index++);
                field.type = collect_type({",", ")"});
                item.fields.push_back(std::move(field));
                accept(",");
            }
            expect(")", "to close tuple struct");
            accept(";");
            if (accepted) items_.push_back(std::move(item));
            return;
        }
        if (!expect("{", "to open struct body")) return;
        while (!at_end() && !check("}")) {
            parse_attributes();
            skip_visibility();
            if (check("}")) break;
            if (!check_kind(Tok::IDENT)) {
                advance();
                continue;
            }
            RawField field;
            field.name = peek().text;
            advance();
            if (!expect(":", "after field name")) return;
            field.type = collect_type({",", "}"});
            item.fields.push_back(std::move(field));
            accept(",");
        }
        expect("}", "to close struct body");
        if (accepted) items_.push_back(std::move(item));
    }

    void parse_union(const Attrs &attrs) {
        if (!check_kind(Tok::IDENT)) {
            fail("union name expected");
            return;
        }
        RawItem item;
        item.kind = RawItem::Kind::UNION;
        item.name = peek().text;
        item.align_override = attrs.align;
        item.packed_align = attrs.packed_align;
        const bool accepted = attrs.repr_c;
        advance();
        parse_generics_if_any();
        if (!expect("{", "to open union body")) return;
        while (!at_end() && !check("}")) {
            parse_attributes();
            skip_visibility();
            if (check("}")) break;
            if (!check_kind(Tok::IDENT)) {
                advance();
                continue;
            }
            RawField field;
            field.name = peek().text;
            advance();
            if (!expect(":", "after union field name")) return;
            field.type = collect_type({",", "}"});
            item.fields.push_back(std::move(field));
            accept(",");
        }
        expect("}", "to close union body");
        if (accepted) items_.push_back(std::move(item));
    }

    void parse_enum(const Attrs &attrs) {
        if (!check_kind(Tok::IDENT)) {
            fail("enum name expected");
            return;
        }
        RawItem item;
        item.kind = RawItem::Kind::ENUM;
        item.name = peek().text;
        item.enum_size = attrs.int_size == 0 ? 4 : attrs.int_size;
        advance();
        parse_generics_if_any();
        skip_balanced("{", "}");
        if (attrs.repr_c) items_.push_back(std::move(item));
    }

    void parse_alias() {
        if (!check_kind(Tok::IDENT)) {
            fail("type alias name expected");
            return;
        }
        RawItem item;
        item.kind = RawItem::Kind::ALIAS;
        item.name = peek().text;
        advance();
        parse_generics_if_any();
        if (!expect("=", "in type alias")) return;
        RawField underlying;
        underlying.name = "underlying";
        underlying.type = collect_type({";"});
        item.fields.push_back(std::move(underlying));
        accept(";");
        items_.push_back(std::move(item));
    }

    void parse_extern(const Attrs &attrs) {
        bool is_c = true;
        if (check_kind(Tok::STRING)) {
            is_c = peek().text == "C" || peek().text == "c";
            advance();
        }
        if (accept("{")) {
            while (!at_end() && !check("}")) {
                const Attrs function_attrs = parse_attributes();
                skip_visibility();
                bool is_unsafe = false;
                while (check("unsafe") || check("const")) {
                    if (check("unsafe")) is_unsafe = true;
                    advance();
                }
                if (accept("fn")) {
                    parse_extern_function_signature(is_c, is_unsafe, function_attrs);
                } else {
                    advance();
                }
            }
            expect("}", "to close extern block");
            return;
        }
        // `extern "C" fn ...` definition.
        bool is_unsafe = false;
        while (check("unsafe") || check("const")) {
            if (check("unsafe")) is_unsafe = true;
            advance();
        }
        if (accept("fn")) parse_function(is_c, is_unsafe, attrs);
    }

    // A function declaration inside an `extern` block: `fn name(args) -> ret;`
    void parse_extern_function_signature(bool is_c, bool is_unsafe, const Attrs &attrs) {
        RawFunction function;
        function.extern_c = is_c;
        function.is_unsafe = is_unsafe;
        function.symbol = attrs.export_name.empty() ? attrs.link_name : attrs.export_name;
        if (check_kind(Tok::IDENT)) {
            function.name = peek().text;
            advance();
        }
        parse_parameter_list(function.parameters, function.has_receiver);
        if (accept("->")) function.return_type = collect_type({";", "{"});
        accept(";");
        skip_balanced("{", "}");
        if (!function.name.empty()) functions_.push_back(std::move(function));
    }

    void parse_function(bool is_c = false, bool is_unsafe = false, const Attrs &attrs = Attrs{}) {
        RawFunction function;
        function.extern_c = is_c;
        function.is_unsafe = is_unsafe;
        function.symbol = attrs.export_name.empty() ? attrs.link_name : attrs.export_name;
        if (check_kind(Tok::IDENT)) {
            function.name = peek().text;
            advance();
        }
        parse_parameter_list(function.parameters, function.has_receiver);
        if (accept("->")) function.return_type = collect_type({";", "{"});
        accept(";");
        skip_balanced("{", "}");
        if (!function.name.empty()) functions_.push_back(std::move(function));
    }

    void parse_parameter_list(std::vector<RawField> &parameters, bool &has_receiver) {
        if (!expect("(", "to open parameter list")) return;
        while (!at_end() && !check(")")) {
            parse_attributes();
            const bool reference_receiver = check("&") && (check("self", 1) || (check("mut", 1) && check("self", 2)));
            if (reference_receiver) {
                // Receiver (`&self`, `&mut self`) — not part of the C ABI.
                has_receiver = true;
                advance();
                accept("mut");
                accept("self");
                if (check(":")) {
                    advance();
                    collect_type({",", ")"});
                }
                accept(",");
                continue;
            }
            if (accept("self")) {
                has_receiver = true;
                accept(",");
                continue;
            }
            if (accept("mut")) {}
            std::vector<std::string> first = collect_type({":", ",", ")"});
            RawField parameter;
            if (check(":")) {
                advance();
                parameter.name = join(first);
                parameter.type = collect_type({",", ")"});
            } else {
                parameter.type = std::move(first);
            }
            parameters.push_back(std::move(parameter));
            accept(",");
        }
        expect(")", "to close parameter list");
    }
};

std::string unsupported_abi_type_hint(const std::string &spelling) {
    struct Entry {
        const char *prefix;
        bool exact;
        const char *hint;
    };
    static const Entry entries[] = {
        {"Option<", false,
         "Rust Option<T> has no implicit ABI layout; add an explicit [[contract]] or wrap it in repr(C)"               },
        {   "Box<", false,      "Rust Box<T> is an owned pointer; add an explicit [[contract]]/[[owned]] or use *mut T"},
        {   "Vec<", false, "Rust Vec<T> is an owned buffer; add an explicit [[contract]] or pass a pointer plus length"},
        { "String",  true,   "Rust String is an owned buffer; add an explicit [[contract]] or use abix_str/*const char"},
    };
    for (const Entry &entry : entries) {
        if (entry.exact ? spelling == entry.prefix : spelling.rfind(entry.prefix, 0) == 0) return entry.hint;
    }
    if (spelling.rfind("dyn ", 0) == 0) return "Rust trait objects need an explicit contract or a repr(C) wrapper";
    return {};
}

struct Resolved {
    amc::Hash128 id{};
    uint32_t size = 0;
    uint32_t align = 0;
};

// Builds ABIX IR from the parsed raw items, computing C layout.
class Builder {
public:
    Builder(std::vector<RawItem> items, std::vector<RawFunction> functions, TargetFacts target)
        : items_(std::move(items))
        , functions_(std::move(functions))
        , target_(target) {
        for (size_t i = 0; i < items_.size(); ++i)
            by_name_.emplace(items_[i].name, i);
    }

    amc::ABIModule build(const std::vector<std::string> &wanted, const std::vector<std::string> &explicit_functions) {
        module_.package_name = "rust";
        module_.arch = target_.arch;
        module_.os = target_.os;
        module_.target_abi = target_.target_abi;
        module_.pointer_bits = target_.pointer_bits;
        module_.endianness = target_.endianness;

        for (const auto &name : wanted) {
            if (by_name_.count(name)) {
                resolve_item(name);
                continue;
            }
            bool matched = false;
            for (const auto &function : functions_) {
                if (function.name != name) continue;
                matched = true;
                if (!function.extern_c) {
                    set_error("function '" + name + "' is not extern \"C\"; use [[rust.expose]] to generate a wrapper");
                } else {
                    add_function(function);
                }
                break;
            }
            // An explicit symbol is a contract: a name that resolves to no
            // declaration must fail instead of producing a smaller artifact.
            if (!matched) set_error("symbol '" + name + "' was not found in the imported files");
        }
        // Explicit [[rust.expose]] functions are selected even when they are not
        // listed in [export] symbols. Wrappers are emitted as `extern "C"` raw
        // functions before this point.
        for (const auto &name : explicit_functions) {
            if (by_name_.count(name)) continue;
            bool matched = false;
            for (const auto &function : functions_)
                if (function.name == name && function.extern_c) {
                    add_function(function);
                    matched = true;
                    break;
                }
            if (!matched) set_error("exposed function not found or not wrappable: " + name);
        }
        return module_;
    }

    bool ok() const { return error_.empty(); }
    const std::string &error() const { return error_; }

private:
    std::vector<RawItem> items_;
    std::vector<RawFunction> functions_;
    std::unordered_map<std::string, size_t> by_name_;
    std::unordered_map<std::string, int> resolved_;
    std::unordered_map<std::string, int> primitive_ids_;
    std::unordered_map<std::string, bool> added_functions_;
    amc::ABIModule module_;
    TargetFacts target_;
    std::string error_;

    static uint32_t round_up(uint32_t value, uint32_t align) {
        return align <= 1 ? value : (value + align - 1) / align * align;
    }

    void set_error(const std::string &message) {
        if (error_.empty()) error_ = message;
    }

    // `&dyn Trait` and `*const dyn Trait` are fat pointers. Mapping them as a
    // thin pointer would silently change the ABI, so reject them until the user
    // supplies an explicit contract or a repr(C) wrapper.
    bool reject_trait_object(const std::vector<std::string> &tokens, const std::string &context) {
        for (const std::string &token : tokens) {
            if (token != "dyn") continue;
            set_error(context + " uses a trait object (dyn Trait); add an explicit [[contract]] or wrap it in repr(C)");
            return true;
        }
        return false;
    }

    int find_type(amc::Hash128 id) const {
        for (size_t i = 0; i < module_.types.size(); ++i)
            if (module_.types[i].id == id) return static_cast<int>(i);
        return -1;
    }

    bool primitive_spec(const std::string &spelling, amc::PrimitiveABIKind &kind, uint32_t &width,
        amc::FloatFormat &format, bool &signedness, std::string &descriptor) {
        // Pointer-sized Rust/C spellings follow the target, not the host.
        if (spelling == "isize" || spelling == "usize" || spelling == "c_long" || spelling == "c_ulong") {
            const bool is_signed = spelling == "isize" || spelling == "c_long";
            const bool is_c_long = spelling == "c_long" || spelling == "c_ulong";
            width = is_c_long ? target_.c_long_size : target_.pointer_size;
            kind = is_signed ? amc::PrimitiveABIKind::AMC_SINT : amc::PrimitiveABIKind::AMC_UINT;
            format = amc::FloatFormat::NONE;
            signedness = is_signed;
            descriptor = fmt::format("prim:{}{}", is_signed ? 'i' : 'u', width * 8);
            return true;
        }
        struct Spec {
            amc::PrimitiveABIKind kind;
            uint32_t width;
            amc::FloatFormat format;
            bool is_signed;
            const char *descriptor;
        };
        static const std::unordered_map<std::string, Spec> specs = {
            {       "bool",         {amc::PrimitiveABIKind::AMC_BOOL, 1, amc::FloatFormat::NONE, false, "prim:bool"}},
            {       "char",     {amc::PrimitiveABIKind::AMC_CHAR32, 4, amc::FloatFormat::NONE, false, "prim:char32"}},
            {         "i8",            {amc::PrimitiveABIKind::AMC_SINT, 1, amc::FloatFormat::NONE, true, "prim:i8"}},
            {        "i16",           {amc::PrimitiveABIKind::AMC_SINT, 2, amc::FloatFormat::NONE, true, "prim:i16"}},
            {        "i32",           {amc::PrimitiveABIKind::AMC_SINT, 4, amc::FloatFormat::NONE, true, "prim:i32"}},
            {        "i64",           {amc::PrimitiveABIKind::AMC_SINT, 8, amc::FloatFormat::NONE, true, "prim:i64"}},
            {       "i128",         {amc::PrimitiveABIKind::AMC_SINT, 16, amc::FloatFormat::NONE, true, "prim:i128"}},
            {         "u8",           {amc::PrimitiveABIKind::AMC_UINT, 1, amc::FloatFormat::NONE, false, "prim:u8"}},
            {        "u16",          {amc::PrimitiveABIKind::AMC_UINT, 2, amc::FloatFormat::NONE, false, "prim:u16"}},
            {        "u32",          {amc::PrimitiveABIKind::AMC_UINT, 4, amc::FloatFormat::NONE, false, "prim:u32"}},
            {        "u64",          {amc::PrimitiveABIKind::AMC_UINT, 8, amc::FloatFormat::NONE, false, "prim:u64"}},
            {       "u128",        {amc::PrimitiveABIKind::AMC_UINT, 16, amc::FloatFormat::NONE, false, "prim:u128"}},
            {        "f32",   {amc::PrimitiveABIKind::AMC_FLOAT, 4, amc::FloatFormat::IEEE32, false, "prim:fieee32"}},
            {        "f64",   {amc::PrimitiveABIKind::AMC_FLOAT, 8, amc::FloatFormat::IEEE64, false, "prim:fieee64"}},
            {     "c_char", {amc::PrimitiveABIKind::AMC_CHAR_SIGNED, 1, amc::FloatFormat::NONE, true, "prim:char_s"}},
            {    "c_schar",        {amc::PrimitiveABIKind::AMC_SCHAR, 1, amc::FloatFormat::NONE, true, "prim:schar"}},
            {    "c_uchar",       {amc::PrimitiveABIKind::AMC_UCHAR, 1, amc::FloatFormat::NONE, false, "prim:uchar"}},
            {    "c_short",           {amc::PrimitiveABIKind::AMC_SINT, 2, amc::FloatFormat::NONE, true, "prim:i16"}},
            {   "c_ushort",          {amc::PrimitiveABIKind::AMC_UINT, 2, amc::FloatFormat::NONE, false, "prim:u16"}},
            {      "c_int",           {amc::PrimitiveABIKind::AMC_SINT, 4, amc::FloatFormat::NONE, true, "prim:i32"}},
            {     "c_uint",          {amc::PrimitiveABIKind::AMC_UINT, 4, amc::FloatFormat::NONE, false, "prim:u32"}},
            { "c_longlong",           {amc::PrimitiveABIKind::AMC_SINT, 8, amc::FloatFormat::NONE, true, "prim:i64"}},
            {"c_ulonglong",          {amc::PrimitiveABIKind::AMC_UINT, 8, amc::FloatFormat::NONE, false, "prim:u64"}},
            {    "c_float",   {amc::PrimitiveABIKind::AMC_FLOAT, 4, amc::FloatFormat::IEEE32, false, "prim:fieee32"}},
            {   "c_double",   {amc::PrimitiveABIKind::AMC_FLOAT, 8, amc::FloatFormat::IEEE64, false, "prim:fieee64"}},
        };
        const auto it = specs.find(spelling);
        if (it == specs.end()) return false;
        kind = it->second.kind;
        width = it->second.width;
        format = it->second.format;
        signedness = it->second.is_signed;
        descriptor = it->second.descriptor;
        return true;
    }

    int add_primitive(amc::PrimitiveABIKind kind, uint32_t width, amc::FloatFormat format, bool signedness,
        const std::string &descriptor, const std::string &spelling) {
        const auto seen = primitive_ids_.find(descriptor);
        if (seen != primitive_ids_.end()) return seen->second;
        amc::Type type;
        type.name = spelling;
        type.kind = amc::TypeKind::PRIMITIVE;
        type.id = amc::hash_text(descriptor, kTypeDomain);
        type.size = width;
        type.align = width >= 16 ? 16 : (width == 0 ? 1 : width);
        type.primitive_abi = amc::primitive_abi(width, kind, format, signedness);
        const int index = static_cast<int>(module_.types.size());
        module_.types.push_back(std::move(type));
        primitive_ids_.emplace(descriptor, index);
        return index;
    }

    Resolved resolve_type(const std::vector<std::string> &tokens) {
        if (tokens.empty()) {
            set_error("empty type expression");
            return {};
        }
        // Reference / raw pointer.
        if (tokens[0] == "*" || tokens[0] == "&") {
            size_t i = 1;
            bool is_const = tokens[0] == "&";
            while (i < tokens.size() && (tokens[i] == "const" || tokens[i] == "mut")) {
                if (tokens[i] == "const") is_const = true;
                if (tokens[i] == "mut") is_const = false;
                ++i;
            }
            std::string name;
            for (const auto &token : tokens)
                name += token;
            // Pointer identity is the pointee TypeID plus constness, never the
            // spelling. Resolve the pointee first when possible; a self-pointer
            // (`*mut Node` inside `Node`) is still being resolved, so derive
            // the nominal pointee TypeID from the tokens instead of failing.
            std::vector<std::string> pointee_tokens(tokens.begin() + static_cast<std::ptrdiff_t>(i), tokens.end());
            amc::Hash128 pointee_id{};
            bool pointee_recorded = false;
            if (!pointee_tokens.empty()) {
                const std::string saved_error = error_;
                error_.clear();
                const Resolved pointee = resolve_type(pointee_tokens);
                if (error_.empty()) {
                    pointee_id = pointee.id;
                    pointee_recorded = true;
                } else if (error_.find("recursive type without indirection") != std::string::npos) {
                    // A self-pointer is resolved later; its nominal TypeID is
                    // still derivable from the tokens and will exist in the
                    // finished module.
                    error_ = saved_error;
                    pointee_id = fallback_type_id(pointee_tokens);
                    pointee_recorded = true;
                } else {
                    error_ = saved_error;
                    pointee_id = fallback_type_id(pointee_tokens);
                }
            }
            const amc::Hash128 pointer_id = pointee_id == amc::Hash128{} ? amc::hash_text(name, kTypeDomain)
                                                                         : amc::pointer_type_id(pointee_id, is_const);
            const Resolved pointer =
                add_aggregate_ref(name, target_.pointer_size, target_.pointer_size, amc::TypeKind::POINTER, pointer_id);
            if (pointee_recorded)
                module_.pointees.push_back({pointer.id, pointee_id, is_const ? amc::pointee_const : 0u});
            return pointer;
        }
        // Fixed-size array `[T; N]`.
        if (tokens[0] == "[" && tokens.back() == "]") {
            size_t semicolon = tokens.size();
            for (size_t i = 1; i < tokens.size(); ++i)
                if (tokens[i] == ";") {
                    semicolon = i;
                    break;
                }
            if (semicolon >= tokens.size() - 1 || semicolon + 1 >= tokens.size() - 1) {
                set_error("malformed array type");
                return {};
            }
            std::vector<std::string> element(tokens.begin() + 1, tokens.begin() + semicolon);
            uint64_t count = 0;
            try {
                count = std::stoull(tokens[semicolon + 1]);
            } catch (...) {
                set_error("malformed array length");
                return {};
            }
            const Resolved inner = resolve_type(element);
            if (!ok()) return {};
            std::string name;
            for (const auto &token : tokens)
                name += token;
            amc::Type type;
            type.name = name;
            type.kind = amc::TypeKind::ARRAY;
            amc::assign_type_identity(type);
            type.array_count = static_cast<uint32_t>(count);
            type.element_type = inner.id;
            type.size = static_cast<uint32_t>(inner.size * count);
            type.align = inner.align;
            for (const auto &existing : module_.types) {
                if (existing.id == type.id) return {existing.id, existing.size, existing.align};
            }
            const int index = static_cast<int>(module_.types.size());
            module_.types.push_back(std::move(type));
            return {module_.types[static_cast<size_t>(index)].id, module_.types[static_cast<size_t>(index)].size,
                module_.types[static_cast<size_t>(index)].align};
        }
        // `()` -> C void (only meaningful as a return type; not emitted).
        if (tokens.size() == 2 && tokens[0] == "(" && tokens[1] == ")") {
            const int index =
                add_primitive(amc::PrimitiveABIKind::AMC_VOID, 0, amc::FloatFormat::NONE, false, "prim:void", "void");
            return {module_.types[static_cast<size_t>(index)].id, 0, 1};
        }
        std::string spelling;
        for (const auto &token : tokens)
            spelling += token;
        amc::PrimitiveABIKind kind;
        uint32_t width = 0;
        amc::FloatFormat format = amc::FloatFormat::NONE;
        bool signedness = false;
        std::string descriptor;
        if (tokens.size() == 1 && primitive_spec(spelling, kind, width, format, signedness, descriptor)) {
            const int index = add_primitive(kind, width, format, signedness, descriptor, spelling);
            return {module_.types[static_cast<size_t>(index)].id, width, width >= 16 ? 16 : (width == 0 ? 1 : width)};
        }
        // Named type.
        if (!by_name_.count(spelling)) {
            const std::string hint = unsupported_abi_type_hint(spelling);
            set_error("unknown type: " + spelling + (hint.empty() ? std::string{} : " (" + hint + ")"));
            return {};
        }
        const int index = resolve_item(spelling);
        if (index < 0) return {};
        return {module_.types[static_cast<size_t>(index)].id, module_.types[static_cast<size_t>(index)].size,
            module_.types[static_cast<size_t>(index)].align};
    }

    amc::Hash128 fallback_type_id(const std::vector<std::string> &tokens) const {
        if (tokens.empty()) return {};
        if (tokens[0] == "*" || tokens[0] == "&") {
            size_t i = 1;
            bool is_const = tokens[0] == "&";
            while (i < tokens.size() && (tokens[i] == "const" || tokens[i] == "mut")) {
                if (tokens[i] == "const") is_const = true;
                if (tokens[i] == "mut") is_const = false;
                ++i;
            }
            const std::vector<std::string> pointee(tokens.begin() + static_cast<std::ptrdiff_t>(i), tokens.end());
            const amc::Hash128 pointee_id = fallback_type_id(pointee);
            return pointee_id == amc::Hash128{} ? amc::Hash128{} : amc::pointer_type_id(pointee_id, is_const);
        }
        std::string name;
        for (const auto &token : tokens)
            name += token;
        return amc::hash_text(name, kTypeDomain);
    }

    Resolved add_aggregate_ref(
        const std::string &name, uint32_t size, uint32_t align, amc::TypeKind kind, amc::Hash128 id = {}) {
        if (id == amc::Hash128{}) id = amc::hash_text(name, kTypeDomain);
        // Pointer spellings repeat across parameters and returns; reuse the
        // first record so the module never carries duplicate TypeIDs.
        for (const auto &type : module_.types) {
            if (type.id == id) return {type.id, type.size, type.align};
        }
        amc::Type type;
        type.name = name;
        type.kind = kind;
        type.id = id;
        type.size = size;
        type.align = align;
        const int index = static_cast<int>(module_.types.size());
        module_.types.push_back(std::move(type));
        return {module_.types[static_cast<size_t>(index)].id, size, align};
    }

    int resolve_item(const std::string &name) {
        const auto cached = resolved_.find(name);
        if (cached != resolved_.end()) {
            if (cached->second < 0) {
                set_error("recursive type without indirection: " + name);
                return -1;
            }
            return cached->second;
        }
        const auto found = by_name_.find(name);
        if (found == by_name_.end()) {
            set_error("unknown type: " + name);
            return -1;
        }
        const RawItem &item = items_[found->second];
        resolved_[name] = -1;   // mark in progress
        if (item.kind == RawItem::Kind::ALIAS) {
            return finish_alias(item);
        }
        if (item.kind == RawItem::Kind::UNION) {
            return finish_union(item);
        }
        if (item.kind == RawItem::Kind::ENUM) {
            amc::Type type;
            type.name = item.name;
            type.kind = amc::TypeKind::ENUM;
            amc::assign_type_identity(type);
            type.size = item.explicit_layout ? static_cast<uint32_t>(item.explicit_size)
                                             : (item.enum_size == 0 ? 4 : item.enum_size);
            type.align = item.explicit_layout ? (item.explicit_align == 0 ? 1 : item.explicit_align) : type.size;
            const int index = static_cast<int>(module_.types.size());
            module_.types.push_back(std::move(type));
            resolved_[name] = index;
            return index;
        }
        return finish_record(item);
    }

    int finish_union(const RawItem &item) {
        amc::Type type;
        type.name = item.name;
        type.kind = amc::TypeKind::RECORD;
        amc::assign_type_identity(type);
        const int index = static_cast<int>(module_.types.size());
        module_.types.push_back(type);

        // Resolve every field before reserving the record's field range. A
        // nested record can add its own fields during resolution; reserving
        // first would make the parent's field range overlap the child's.
        std::vector<Resolved> field_types;
        field_types.reserve(item.fields.size());
        for (const auto &raw : item.fields) {
            const std::string context = fmt::format("field '{}::{}'", item.name, raw.name);
            if (reject_trait_object(raw.type, context)) return -1;
            field_types.push_back(resolve_type(raw.type));
            if (!ok()) return -1;
        }
        auto &record = module_.types[static_cast<size_t>(index)];
        record.field_begin = static_cast<uint32_t>(module_.fields.size());
        uint32_t size = 0;
        uint32_t align = 1;
        for (size_t field_index = 0; field_index < item.fields.size(); ++field_index) {
            const auto &raw = item.fields[field_index];
            const Resolved &field_type = field_types[field_index];
            amc::Field field;
            field.owner_type = type.id;
            field.name = raw.name.empty() ? fmt::format("field{}", module_.fields.size()) : raw.name;
            field.type_id = field_type.id;
            field.offset = 0;
            module_.fields.push_back(std::move(field));
            size = std::max(size, field_type.size);
            align = std::max(align, field_type.align == 0 ? 1 : field_type.align);
        }
        if (item.packed_align != 0) align = std::min(align, item.packed_align);
        if (item.align_override != 0) align = std::max(align, item.align_override);
        if (size == 0) size = 1;
        record.field_count = static_cast<uint32_t>(module_.fields.size()) - record.field_begin;
        record.size = item.explicit_layout ? static_cast<uint32_t>(item.explicit_size) : round_up(size, align);
        record.align =
            item.explicit_layout ? (item.explicit_align == 0 ? 1 : item.explicit_align) : (align == 0 ? 1 : align);
        std::vector<amc::Field> layout(module_.fields.begin() + record.field_begin, module_.fields.end());
        record.layout_hash = amc::canonical_layout_hash(module_, record, layout);
        resolved_[item.name] = index;
        return index;
    }

    int finish_alias(const RawItem &item) {
        amc::Type type;
        type.name = item.name;
        type.kind = amc::TypeKind::ALIAS;
        amc::assign_type_identity(type);
        const int index = static_cast<int>(module_.types.size());
        module_.types.push_back(type);
        const Resolved underlying =
            resolve_type(item.fields.empty() ? std::vector<std::string>{} : item.fields[0].type);
        if (!ok()) return -1;
        auto &record = module_.types[static_cast<size_t>(index)];
        record.field_begin = static_cast<uint32_t>(module_.fields.size());
        record.field_count = 1;
        record.size = item.explicit_layout ? static_cast<uint32_t>(item.explicit_size) : underlying.size;
        record.align = item.explicit_layout ? (item.explicit_align == 0 ? 1 : item.explicit_align)
                                            : (underlying.align == 0 ? 1 : underlying.align);
        module_.fields.push_back({record.id, "underlying", underlying.id, 0, 0});
        resolved_[item.name] = index;
        return index;
    }

    int finish_record(const RawItem &item) {
        amc::Type type;
        type.name = item.name;
        type.kind = amc::TypeKind::RECORD;
        amc::assign_type_identity(type);
        const int index = static_cast<int>(module_.types.size());
        module_.types.push_back(type);

        if (item.transparent && item.fields.size() != 1) {
            set_error("repr(transparent) requires exactly one field: " + item.name);
            return -1;
        }
        // Resolve every field before reserving the record's field range. A
        // nested record can add its own fields during resolution; reserving
        // first would make the parent's field range overlap the child's.
        std::vector<Resolved> field_types;
        field_types.reserve(item.fields.size());
        for (const auto &raw : item.fields) {
            const std::string context = fmt::format("field '{}::{}'", item.name, raw.name);
            if (reject_trait_object(raw.type, context)) return -1;
            field_types.push_back(resolve_type(raw.type));
            if (!ok()) return -1;
        }
        auto &record = module_.types[static_cast<size_t>(index)];
        record.field_begin = static_cast<uint32_t>(module_.fields.size());
        uint32_t offset = 0;
        uint32_t align = 1;
        for (size_t field_index = 0; field_index < item.fields.size(); ++field_index) {
            const auto &raw = item.fields[field_index];
            const Resolved &field_type = field_types[field_index];
            const uint32_t natural_align = field_type.align == 0 ? 1 : field_type.align;
            const uint32_t field_align =
                item.packed_align != 0 ? std::min(item.packed_align, natural_align) : natural_align;
            offset = round_up(offset, field_align);
            amc::Field field;
            field.owner_type = type.id;
            field.name = raw.name.empty() ? fmt::format("field{}", module_.fields.size()) : raw.name;
            field.type_id = field_type.id;
            field.offset = item.explicit_layout && field_index < item.explicit_offsets.size()
                             ? static_cast<uint32_t>(item.explicit_offsets[field_index])
                             : offset;
            offset += field_type.size;
            align = std::max(align, field_align);
            module_.fields.push_back(std::move(field));
        }
        if (item.packed_align != 0) align = std::min(align, item.packed_align);
        if (item.align_override != 0) align = std::max(align, item.align_override);
        const uint32_t size = round_up(offset, align);
        record.field_count = static_cast<uint32_t>(module_.fields.size()) - record.field_begin;
        record.size = item.explicit_layout ? static_cast<uint32_t>(item.explicit_size) : (size == 0 ? 1 : size);
        record.align =
            item.explicit_layout ? (item.explicit_align == 0 ? 1 : item.explicit_align) : (align == 0 ? 1 : align);
        std::vector<amc::Field> layout(module_.fields.begin() + record.field_begin, module_.fields.end());
        record.layout_hash = amc::canonical_layout_hash(module_, record, layout);
        resolved_[item.name] = index;
        return index;
    }

    void add_function(const RawFunction &raw) {
        if (!added_functions_.emplace(raw.name, true).second) return;
        const std::string context = fmt::format("function '{}'", raw.name);
        if (reject_trait_object(raw.return_type, context)) return;
        for (const auto &parameter : raw.parameters)
            if (reject_trait_object(parameter.type, context)) return;
        const bool void_return =
            raw.return_type.empty()
            || (raw.return_type.size() == 2 && raw.return_type[0] == "(" && raw.return_type[1] == ")");
        amc::Function function;
        function.name = raw.name;
        function.symbol = raw.symbol.empty() ? raw.name : raw.symbol;
        function.calling_convention = amc::function_cc_c;
        if (raw.has_receiver) function.flags |= amc::function_has_this;
        if (void_return) {
            const int void_index =
                add_primitive(amc::PrimitiveABIKind::AMC_VOID, 0, amc::FloatFormat::NONE, false, "prim:void", "void");
            function.return_type = module_.types[static_cast<size_t>(void_index)].id;
        } else {
            const Resolved result = resolve_type(raw.return_type);
            if (!ok()) return;
            function.return_type = result.id;
        }
        for (const auto &parameter : raw.parameters) {
            if (parameter.type.empty()) continue;
            if (parameter.type.size() == 2 && parameter.type[0] == "(" && parameter.type[1] == ")") continue;
            const Resolved resolved = resolve_type(parameter.type);
            if (!ok()) return;
            function.params.push_back({parameter.name, resolved.id, 0});
        }
        function.signature = amc::signature_hash(function);
        module_.functions.push_back(std::move(function));
    }
};

std::string helper_simple_name(std::string name) {
    if (name.rfind("rust:", 0) == 0) name.erase(0, 5);
    const size_t generic = name.find('<');
    std::string base = generic == std::string::npos ? name : name.substr(0, generic);
    const std::string suffix = generic == std::string::npos ? std::string{} : name.substr(generic);
    const size_t separator = base.rfind("::");
    if (separator != std::string::npos) base.erase(0, separator + 2);
    return base + suffix;
}

std::string helper_type_spelling(std::string text, const std::unordered_map<std::string, std::string> &names) {
    if (text.rfind("rust:", 0) == 0) text.erase(0, 5);
    if (const auto exact = names.find(text); exact != names.end()) return exact->second;
    if (const auto exact = names.find("rust:" + text); exact != names.end()) return exact->second;
    for (const char *prefix : {"*const ", "*mut ", "&mut ", "&"}) {
        const std::string qualifier(prefix);
        if (text.rfind(qualifier, 0) == 0)
            return qualifier + helper_type_spelling(text.substr(qualifier.size()), names);
    }
    return helper_simple_name(text);
}

std::vector<std::string> helper_type_tokens(
    const std::string &text, const std::unordered_map<std::string, std::string> &names) {
    std::vector<Token> tokens = lex(helper_type_spelling(text, names));
    std::vector<std::string> out;
    for (const Token &token : tokens)
        if (token.kind != Tok::END) out.push_back(token.text);
    return out;
}

RawItem::Kind helper_raw_kind(const std::string &kind) {
    if (kind == "union") return RawItem::Kind::UNION;
    if (kind == "enum") return RawItem::Kind::ENUM;
    if (kind == "alias") return RawItem::Kind::ALIAS;
    return RawItem::Kind::RECORD;
}

void apply_helper_repr(const HelperType &type, RawItem &item) {
    for (const std::string &repr : type.repr) {
        if (repr == "transparent") item.transparent = true;
        if (repr.rfind("packed(", 0) == 0) {
            try {
                item.packed_align = static_cast<uint32_t>(std::stoul(repr.substr(7)));
            } catch (...) {
                item.packed_align = 1;
            }
        }
        if (repr.rfind("align(", 0) == 0) {
            try {
                item.align_override = static_cast<uint32_t>(std::stoul(repr.substr(6)));
            } catch (...) {
                item.align_override = 0;
            }
        }
        if (repr == "u8")
            item.enum_size = 1;
        else if (repr == "u16" || repr == "i16")
            item.enum_size = 2;
        else if (repr == "u32" || repr == "i32")
            item.enum_size = 4;
        else if (repr == "u64" || repr == "i64")
            item.enum_size = 8;
    }
}

void merge_helper_types(
    const HelperDocument &document, std::vector<RawItem> &items, std::unordered_map<std::string, std::string> &names) {
    std::unordered_map<std::string, size_t> index;
    for (size_t i = 0; i < items.size(); ++i)
        index.emplace(items[i].name, i);
    for (const HelperType &type : document.types)
        names.emplace(type.id, helper_simple_name(type.name.empty() ? type.path : type.name));

    for (const HelperType &type : document.types) {
        if (type.generic) continue;
        const std::string name = helper_simple_name(type.name.empty() ? type.path : type.name);
        auto found = index.find(name);
        if (found == index.end()) {
            RawItem item;
            item.name = name;
            found = index.emplace(name, items.size()).first;
            items.push_back(std::move(item));
        }
        RawItem &item = items[found->second];
        item.kind = helper_raw_kind(type.kind);
        item.explicit_layout = true;
        item.explicit_size = type.size;
        item.explicit_align = type.align;
        item.explicit_offsets.clear();
        apply_helper_repr(type, item);
        if (type.kind == "enum") {
            item.fields.clear();
            continue;
        }
        if (type.kind == "alias") {
            item.fields.clear();
            RawField field;
            field.name = "underlying";
            field.type = helper_type_tokens(type.underlying, names);
            item.fields.push_back(std::move(field));
            continue;
        }
        item.fields.clear();
        for (const HelperField &field : type.fields) {
            RawField raw;
            raw.name = field.name;
            raw.type = helper_type_tokens(field.type, names);
            item.fields.push_back(std::move(raw));
            item.explicit_offsets.push_back(field.offset);
        }
    }
}

void merge_helper_functions(const HelperDocument &document, std::vector<RawFunction> &functions,
    const std::unordered_map<std::string, std::string> &names) {
    std::unordered_map<std::string, bool> seen;
    for (const RawFunction &function : functions)
        seen.emplace(function.name, true);
    for (const HelperFunction &function : document.functions) {
        if (function.has_receiver || function.kind == "method" || function.abi != "C") continue;
        if (!seen.emplace(function.name, true).second) continue;
        RawFunction raw;
        raw.name = function.name;
        raw.symbol = function.symbol;
        raw.extern_c = true;
        for (const HelperField &parameter : function.parameters) {
            RawField field;
            field.name = parameter.name;
            field.type = helper_type_tokens(parameter.type, names);
            raw.parameters.push_back(std::move(field));
        }
        raw.return_type = helper_type_tokens(function.return_type, names);
        functions.push_back(std::move(raw));
    }
}

std::string cross_validate_helper(const HelperDocument &document, const amc::ABIModule &parser_module) {
    std::string mismatches;
    for (const HelperType &type : document.types) {
        if (type.generic) continue;
        const std::string name = helper_simple_name(type.name.empty() ? type.path : type.name);
        const amc::Type *parsed = nullptr;
        for (const amc::Type &candidate : parser_module.types)
            if (candidate.name == name) {
                parsed = &candidate;
                break;
            }
        if (parsed == nullptr) continue;
        if (parsed->size != type.size || parsed->align != type.align) {
            mismatches += fmt::format(
                "{}: parser {}/{} helper {}/{}\n", name, parsed->size, parsed->align, type.size, type.align);
            continue;
        }
        if (type.fields.empty()) continue;
        for (const HelperField &field : type.fields) {
            bool found = false;
            for (uint32_t i = 0; i < parsed->field_count; ++i) {
                const amc::Field &candidate = parser_module.fields[parsed->field_begin + i];
                if (candidate.name == field.name && candidate.offset == field.offset) {
                    found = true;
                    break;
                }
            }
            if (!found) mismatches += fmt::format("{}::{}: offset {} differs\n", name, field.name, field.offset);
        }
    }
    return mismatches;
}

}   // namespace

int run_frontend(const char *config_path, const char *output_path) {
    if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
    amc::lang::Config config;
    std::string error;
    if (!amc::lang::config_load(config_path, "rust", config, error)) {
        fmt::print(stderr, "{}\n", error);
        return EXIT_FAILURE;
    }
    llvm::SmallString<256> config_path_abs(config_path);
    if (const std::error_code ec = llvm::sys::fs::make_absolute(config_path_abs)) {
        fmt::print(stderr, "cannot resolve {}: {}\n", config_path, ec.message());
        return EXIT_FAILURE;
    }
    const llvm::StringRef base = llvm::sys::path::parent_path(config_path_abs);

    // Resolve the single target source before running the helper: the helper
    // must be asked for the same concrete rustc target.
    if (config.target.triple.empty()) config.target.triple = amc::lang::default_rust_triple();
    amc::lang::TargetFacts resolved;
    if (!amc::lang::resolve_target_spec(config.target, resolved, error)) {
        fmt::print(stderr, "{}\n", error);
        return EXIT_FAILURE;
    }

    HelperDocument helper;
    if (!config.rust_helper.empty()) {
        std::string helper_error;
        bool helper_fatal = false;
        if (!query_rust_helper(config, resolved, base, helper, helper_error, helper_fatal)) {
            if (helper_fatal) {
                fmt::print(stderr, "{}\n", helper_error);
                return EXIT_FAILURE;
            }
            fmt::print(stderr, "warning: {}\n", helper_error);
        }
    }

    TargetFacts target;
    if (!target_facts_from(resolved, target, error)) {
        fmt::print(stderr, "{}\n", error);
        return EXIT_FAILURE;
    }

    std::vector<RawItem> items;
    std::vector<RawFunction> functions;
    std::unordered_map<std::string, bool> seen_items;
    for (const auto &file : config.files) {
        if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
        llvm::SmallString<256> path(file);
        if (llvm::sys::path::is_relative(path)) {
            llvm::SmallString<256> resolved(base);
            llvm::sys::path::append(resolved, llvm::StringRef(file));
            path = std::move(resolved);
        }
        auto buffer = llvm::MemoryBuffer::getFile(path);
        if (!buffer) {
            fmt::print(stderr, "cannot read {}\n", path.str().str());
            return EXIT_FAILURE;
        }
        std::string source = (*buffer)->getBuffer().str();
        Parser parser(lex(source));
        parser.parse();
        if (!parser.ok()) {
            // The rustc helper is the semantic authority. When it succeeded,
            // advanced syntax the lightweight parser does not model is not a
            // build failure; the helper records those entities instead.
            if (helper.loaded) {
                fmt::print(stderr, "warning: {}: {}\n", path.str().str(), parser.error());
                continue;
            }
            fmt::print(stderr, "{}: {}\n", path.str().str(), parser.error());
            return EXIT_FAILURE;
        }
        for (auto &item : parser.items())
            if (seen_items.emplace(item.name, true).second) items.push_back(std::move(item));
        for (auto &function : parser.functions())
            functions.push_back(std::move(function));
    }
    const std::vector<RawItem> parser_items = items;

    std::vector<std::string> exposed_names;
    std::string wrapper_source;
    std::string boundary_source;
    std::unordered_map<std::string, bool> emitted_boundaries;
    std::unordered_map<std::string, bool> exposed_seen;
    std::unordered_map<std::string, size_t> wrapper_item_counts;

    // `create = "auto"` / `destroy = "auto"` synthesize the mechanical Box
    // thunks. The user still owns the [[owned]]/[[contract]] declarations; AMC
    // only supplies the `Box::new` factory and `Box::from_raw` release.
    std::unordered_map<std::string, bool> auto_owned_generated;
    for (const auto &owned : config.owned) {
        const bool create_auto = owned.create == "auto";
        const bool destroy_auto = owned.destroy == "auto";
        if (!create_auto && !destroy_auto) continue;
        if (!auto_owned_generated.emplace(owned.type, true).second) continue;
        const RawItem *item = nullptr;
        for (const auto &candidate : items)
            if (candidate.name == owned.type) {
                item = &candidate;
                break;
            }
        if (item == nullptr) {
            fmt::print(stderr, "[[owned]] auto thunks reference unknown type: {}\n", owned.type);
            return EXIT_FAILURE;
        }
        if (create_auto) {
            const std::string name = amc::support::auto_create_name(owned.type);
            const std::string item_name = sanitize_ident(name);
            wrapper_source += fmt::format(
                "#[export_name = \"{}\"]\npub extern \"C\" fn {}(value: {}) -> *mut {} {{\n"
                "    Box::into_raw(Box::new(value))\n}}\n\n",
                name, item_name, owned.type, owned.type);
            RawFunction function;
            function.name = name;
            function.extern_c = true;
            function.parameters.push_back({"value", tokens_of(owned.type)});
            function.return_type = tokens_of("*mut " + owned.type);
            functions.push_back(std::move(function));
            exposed_names.push_back(name);
        }
        if (destroy_auto) {
            const std::string name = amc::support::auto_destroy_name(owned.type);
            const std::string item_name = sanitize_ident(name);
            wrapper_source += fmt::format(
                "#[export_name = \"{}\"]\npub extern \"C\" fn {}(ptr: *mut {}) {{\n"
                "    if !ptr.is_null() {{\n"
                "        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {{\n"
                "            drop(Box::from_raw(ptr));\n"
                "        }}));\n"
                "    }}\n}}\n\n",
                name, item_name, owned.type);
            RawFunction function;
            function.name = name;
            function.extern_c = true;
            function.parameters.push_back({"ptr", tokens_of("*mut " + owned.type)});
            functions.push_back(std::move(function));
            exposed_names.push_back(name);
        }
    }

    for (const auto &adapt : config.adaptations) {
        const ContainerKind kind = adapt_kind(adapt.native);
        if (kind == ContainerKind::NONE) {
            fmt::print(stderr, "[[adapt]] native kind is not supported for Rust: {}\n", adapt.native);
            return EXIT_FAILURE;
        }
        if (adapt.target.empty()) {
            fmt::print(stderr, "[[adapt]] requires a boundary target type\n");
            return EXIT_FAILURE;
        }
        if ((kind == ContainerKind::VEC || kind == ContainerKind::OPTION) && adapt.element.empty()) {
            fmt::print(stderr, "[[adapt]] requires an element spelling for {}\n", adapt.native);
            return EXIT_FAILURE;
        }
        if (kind == ContainerKind::BOX && !owner_handle_target(adapt.target)) {
            const std::vector<std::string> target_tokens = tokens_of(adapt.target);
            if (target_tokens.empty() || target_tokens[0] != "*") {
                fmt::print(stderr, "[[adapt]] Box target must be a raw pointer or abix_owner_ spelling\n");
                return EXIT_FAILURE;
            }
        }
    }
    for (const auto &decl : config.rust_exposed) {
        const RawFunction *source = nullptr;
        for (const auto &function : functions) {
            if (function.name == decl.function) {
                source = &function;
                break;
            }
        }
        if (source == nullptr) {
            fmt::print(stderr, "[[rust.expose]] function not found: {}\n", decl.function);
            return EXIT_FAILURE;
        }
        if (source->has_receiver) {
            fmt::print(stderr, "[[rust.expose]] methods are not supported yet: {}\n", decl.function);
            return EXIT_FAILURE;
        }
        const std::string exported = decl.as.empty() ? decl.function : decl.as;
        if (!exposed_seen.emplace(exported, true).second) {
            fmt::print(stderr, "[[rust.expose]] duplicate exported name: {}\n", exported);
            return EXIT_FAILURE;
        }

        std::vector<const amc::lang::AdaptDecl *> parameter_adapts(source->parameters.size(), nullptr);
        const amc::lang::ContractDecl *param_contract = find_contract(config, decl.function);
        bool any_adapted = false;
        for (size_t i = 0; i < source->parameters.size(); ++i) {
            const ContainerType type = detect_container(source->parameters[i].type);
            const bool owned_view_parameter = param_contract != nullptr
                                           && i < param_contract->params.size()
                                           && param_contract->params[i] == "owned-view";
            if (type.kind == ContainerKind::NONE) {
                if (owned_view_parameter) {
                    fmt::print(stderr, "[[rust.expose]] owned-view parameter '{}' must be String or Vec\n",
                        spell_type(source->parameters[i].type));
                    return EXIT_FAILURE;
                }
                continue;
            }
            if (owned_view_parameter && type.kind != ContainerKind::STRING && type.kind != ContainerKind::VEC) {
                fmt::print(stderr, "[[rust.expose]] owned-view parameter '{}' must be String or Vec\n",
                    spell_type(source->parameters[i].type));
                return EXIT_FAILURE;
            }
            const amc::lang::AdaptDecl *adapt = find_adapt(type, config.adaptations, false, owned_view_parameter);
            if (adapt == nullptr) {
                if (owned_view_parameter) {
                    fmt::print(stderr,
                        "[[rust.expose]] owned-view parameter '{}' requires an owned view [[adapt]] target\n",
                        spell_type(source->parameters[i].type));
                    return EXIT_FAILURE;
                }
                continue;
            }
            parameter_adapts[i] = adapt;
            any_adapted = true;
            const std::string element = adapt->element.empty() ? type.element : compact_spelling(adapt->element);
            if (type.kind == ContainerKind::BOX) {
                if (fat_pointer_element(element)) {
                    fmt::print(
                        stderr, "[[rust.expose]] Box<dyn Trait> is a fat pointer; use an opaque handle contract\n");
                    return EXIT_FAILURE;
                }
                if (owner_handle_target(adapt->target)) {
                    ensure_owner_handle_item(items, seen_items, adapt->target, target.pointer_size);
                    if (emitted_boundaries.emplace(adapt->target, true).second)
                        boundary_source += owner_handle_definition(adapt->target);
                    continue;
                }
                const std::string pointee = pointer_pointee(tokens_of(adapt->target));
                if (!type_name_matches(pointee, element)) {
                    fmt::print(
                        stderr, "[[rust.expose]] Box target '*mut {}' does not match Box<{}>\n", pointee, element);
                    return EXIT_FAILURE;
                }
                const amc::lang::OwnedDecl *owned = find_owned(config, element);
                if (owned == nullptr || owned->destroy.empty()) {
                    fmt::print(stderr,
                        "[[rust.expose]] Box parameter '{}' requires [[owned]] type = \"{}\" with a destroy entry\n",
                        decl.function, element);
                    return EXIT_FAILURE;
                }
                const amc::lang::ContractDecl *contract = find_contract(config, decl.function);
                if (contract == nullptr || i >= contract->params.size() || contract->params[i] != "owned") {
                    fmt::print(stderr,
                        "[[rust.expose]] Box parameter '{}' requires [[contract]] params[{}] = \"owned\"\n",
                        decl.function, i);
                    return EXIT_FAILURE;
                }
                continue;
            }
            std::string boundary_error;
            if (owned_view_parameter) {
                if (type.kind == ContainerKind::STRING) {
                    if (!owned_string_target(adapt->target)) {
                        fmt::print(
                            stderr, "[[rust.expose]] owned-view String parameter requires an abix_owned_str target\n");
                        return EXIT_FAILURE;
                    }
                    if (!ensure_owned_string_item(
                            items, seen_items, adapt->target, target.pointer_size, boundary_error)) {
                        fmt::print(stderr, "{}\n", boundary_error);
                        return EXIT_FAILURE;
                    }
                    const std::string view = owned_string_view_name(adapt->target);
                    if (emitted_boundaries.emplace(view, true).second)
                        boundary_source += container_boundary_definition(view, ContainerKind::STRING, "");
                    if (emitted_boundaries.emplace("abix_owner_handle", true).second)
                        boundary_source += owner_handle_definition("abix_owner_handle");
                    if (emitted_boundaries.emplace(adapt->target, true).second)
                        boundary_source += owned_view_definition(adapt->target, view);
                } else {
                    if (!owned_span_target(adapt->target)) {
                        fmt::print(
                            stderr, "[[rust.expose]] owned-view Vec parameter requires an abix_owned_span target\n");
                        return EXIT_FAILURE;
                    }
                    if (!ensure_owned_span_item(
                            items, seen_items, adapt->target, element, target.pointer_size, boundary_error)) {
                        fmt::print(stderr, "{}\n", boundary_error);
                        return EXIT_FAILURE;
                    }
                    const std::string view = owned_span_view_name(adapt->target);
                    if (emitted_boundaries.emplace(view, true).second)
                        boundary_source += container_boundary_definition(view, ContainerKind::VEC, element);
                    if (emitted_boundaries.emplace("abix_owner_handle", true).second)
                        boundary_source += owner_handle_definition("abix_owner_handle");
                    if (emitted_boundaries.emplace(adapt->target, true).second)
                        boundary_source += owned_view_definition(adapt->target, view);
                }
            } else {
                if (!ensure_container_boundary(items, seen_items, adapt->target, type.kind, element, boundary_error)) {
                    fmt::print(stderr, "{}\n", boundary_error);
                    return EXIT_FAILURE;
                }
                if (emitted_boundaries.emplace(adapt->target, true).second)
                    boundary_source += container_boundary_definition(adapt->target, type.kind, element);
            }
        }
        const ContainerType return_container = detect_container(source->return_type);
        const amc::lang::AdaptDecl *return_adapt = nullptr;
        ContainerKind return_kind = ContainerKind::NONE;
        bool return_owner_handle = false;
        bool return_owned_string = false;
        bool return_owned_span = false;
        std::string return_payload;
        std::string return_view;
        if (return_container.kind == ContainerKind::BOX) {
            if (const amc::lang::AdaptDecl *adapt = find_adapt(return_container, config.adaptations, true)) {
                const std::string element =
                    adapt->element.empty() ? return_container.element : compact_spelling(adapt->element);
                if (fat_pointer_element(element)) {
                    fmt::print(
                        stderr, "[[rust.expose]] Box<dyn Trait> is a fat pointer; use an opaque handle contract\n");
                    return EXIT_FAILURE;
                }
                if (owner_handle_target(adapt->target)) {
                    ensure_owner_handle_item(items, seen_items, adapt->target, target.pointer_size);
                    if (emitted_boundaries.emplace(adapt->target, true).second)
                        boundary_source += owner_handle_definition(adapt->target);
                    if (emitted_boundaries.emplace(owner_destroyer_name(element), true).second)
                        boundary_source += owner_destroyer_definition(element);
                    return_adapt = adapt;
                    return_kind = ContainerKind::BOX;
                    return_owner_handle = true;
                    return_payload = element;
                    any_adapted = true;
                } else {
                    const std::string pointee = pointer_pointee(tokens_of(adapt->target));
                    if (!type_name_matches(pointee, element)) {
                        fmt::print(
                            stderr, "[[rust.expose]] Box target '*mut {}' does not match Box<{}>\n", pointee, element);
                        return EXIT_FAILURE;
                    }
                    const amc::lang::OwnedDecl *owned = find_owned(config, element);
                    if (owned == nullptr || owned->destroy.empty()) {
                        fmt::print(stderr,
                            "[[rust.expose]] Box return '{}' requires [[owned]] type = \"{}\" with a destroy entry\n",
                            decl.function, element);
                        return EXIT_FAILURE;
                    }
                    const amc::lang::ContractDecl *contract = find_contract(config, decl.function);
                    if (contract == nullptr || contract->returns != "owned" || contract->release.empty()) {
                        fmt::print(stderr,
                            "[[rust.expose]] Box return '{}' requires [[contract]] returns = \"owned\" and release\n",
                            decl.function);
                        return EXIT_FAILURE;
                    }
                    return_adapt = adapt;
                    return_kind = ContainerKind::BOX;
                    any_adapted = true;
                }
            }
        } else if (return_container.kind == ContainerKind::OPTION) {
            if (const amc::lang::AdaptDecl *adapt = find_adapt(return_container, config.adaptations, true)) {
                const std::string element =
                    adapt->element.empty() ? return_container.element : compact_spelling(adapt->element);
                std::string boundary_error;
                if (!ensure_container_boundary(
                        items, seen_items, adapt->target, ContainerKind::OPTION, element, boundary_error)) {
                    fmt::print(stderr, "{}\n", boundary_error);
                    return EXIT_FAILURE;
                }
                if (emitted_boundaries.emplace(adapt->target, true).second)
                    boundary_source += container_boundary_definition(adapt->target, ContainerKind::OPTION, element);
                return_adapt = adapt;
                return_kind = ContainerKind::OPTION;
                any_adapted = true;
            }
        } else if (return_container.kind == ContainerKind::STRING || return_container.kind == ContainerKind::VEC) {
            if (const amc::lang::AdaptDecl *adapt = find_adapt(return_container, config.adaptations, true)) {
                const std::string element =
                    adapt->element.empty() ? return_container.element : compact_spelling(adapt->element);
                std::string boundary_error;
                if (return_container.kind == ContainerKind::STRING) {
                    if (!owned_string_target(adapt->target)) {
                        fmt::print(stderr, "[[rust.expose]] String return requires an abix_owned_str target\n");
                        return EXIT_FAILURE;
                    }
                    if (!ensure_owned_string_item(
                            items, seen_items, adapt->target, target.pointer_size, boundary_error)) {
                        fmt::print(stderr, "{}\n", boundary_error);
                        return EXIT_FAILURE;
                    }
                    return_view = owned_string_view_name(adapt->target);
                    if (emitted_boundaries.emplace(return_view, true).second)
                        boundary_source += container_boundary_definition(return_view, ContainerKind::STRING, "");
                    if (emitted_boundaries.emplace("abix_owner_handle", true).second)
                        boundary_source += owner_handle_definition("abix_owner_handle");
                    if (emitted_boundaries.emplace(adapt->target, true).second)
                        boundary_source += owned_view_definition(adapt->target, return_view);
                    if (emitted_boundaries.emplace("__amc_owned_str_destroy", true).second)
                        boundary_source += owned_string_destroyer_definition();
                    return_owned_string = true;
                } else {
                    if (!owned_span_target(adapt->target)) {
                        fmt::print(stderr, "[[rust.expose]] Vec return requires an abix_owned_span target\n");
                        return EXIT_FAILURE;
                    }
                    if (!ensure_owned_span_item(
                            items, seen_items, adapt->target, element, target.pointer_size, boundary_error)) {
                        fmt::print(stderr, "{}\n", boundary_error);
                        return EXIT_FAILURE;
                    }
                    return_view = owned_span_view_name(adapt->target);
                    if (emitted_boundaries.emplace(return_view, true).second)
                        boundary_source += container_boundary_definition(return_view, ContainerKind::VEC, element);
                    if (emitted_boundaries.emplace("abix_owner_handle", true).second)
                        boundary_source += owner_handle_definition("abix_owner_handle");
                    if (emitted_boundaries.emplace(adapt->target, true).second)
                        boundary_source += owned_view_definition(adapt->target, return_view);
                    if (emitted_boundaries.emplace(owned_span_destroyer_name(element), true).second)
                        boundary_source += owned_span_destroyer_definition(element);
                    return_owned_span = true;
                }
                return_adapt = adapt;
                return_kind = return_container.kind;
                return_payload = element;
                any_adapted = true;
            } else {
                fmt::print(stderr, "[[rust.expose]] container return '{}' needs an explicit owned contract\n",
                    spell_type(source->return_type));
                return EXIT_FAILURE;
            }
        } else if (return_container.kind != ContainerKind::NONE
                   && find_adapt(return_container, config.adaptations, true) != nullptr) {
            fmt::print(stderr, "[[rust.expose]] container return '{}' needs an explicit owned contract\n",
                spell_type(source->return_type));
            return EXIT_FAILURE;
        }

        // A source function that is already `extern "C"` and keeps its name
        // needs no wrapper. Everything else gets a tiny C-ABI forwarding
        // wrapper so the producer never hand-writes the export. A parameter
        // with a declared [[adapt]] always needs the wrapper because the
        // exported signature differs from the Rust source signature.
        const bool needs_wrapper = !source->extern_c || exported != decl.function || any_adapted;
        if (needs_wrapper) {
            // The wrapper's Rust item name must not collide with the source
            // function; `#[export_name]` controls the C symbol instead.
            const std::string base_item = "__amc_export_" + sanitize_ident(exported);
            const size_t occurrence = wrapper_item_counts[base_item]++;
            const std::string item = occurrence == 0 ? base_item : fmt::format("{}_{}", base_item, occurrence);
            wrapper_source += fmt::format("#[export_name = \"{}\"]\npub extern \"C\" fn {}(", exported, item);
            for (size_t i = 0; i < source->parameters.size(); ++i) {
                if (i != 0) wrapper_source += ", ";
                const auto *adapt = parameter_adapts[i];
                wrapper_source += fmt::format("p{}: {}", i,
                    adapt != nullptr ? spell_type(tokens_of(adapt->target)) : spell_type(source->parameters[i].type));
            }
            wrapper_source += ")";
            const bool void_return =
                source->return_type.empty()
                || (source->return_type.size() == 2 && source->return_type[0] == "(" && source->return_type[1] == ")");
            if (!void_return) {
                wrapper_source += " -> ";
                wrapper_source += return_adapt != nullptr ? spell_type(tokens_of(return_adapt->target))
                                                          : spell_type(source->return_type);
            }
            wrapper_source += " {\n";
            const std::string return_spelling =
                void_return ? std::string()
                            : (return_adapt != nullptr ? spell_type(tokens_of(return_adapt->target))
                                                       : spell_type(source->return_type));
            const auto invalid_owner_return = [&]() -> std::string {
                if (void_return) return "        return;\n";
                if (return_spelling.rfind("abix_result_", 0) == 0)
                    return fmt::format(
                        "        return {} {{ status: 0x7fffffff, reserved: 0, value: unsafe {{ "
                        "core::mem::zeroed() }} }};\n",
                        return_spelling);
                if (return_spelling == "abix_status") return "        return 1;\n";
                // A zeroed owner handle is an all-null handle for both the
                // Option<fn> and *mut c_void destroy field spellings.
                if (return_spelling.rfind("*mut ", 0) == 0) return "        return core::ptr::null_mut();\n";
                if (return_spelling.rfind("*const ", 0) == 0) return "        return core::ptr::null();\n";
                return "        return unsafe { core::mem::zeroed() };\n";
            }();
            for (size_t i = 0; i < source->parameters.size(); ++i) {
                const auto *adapt = parameter_adapts[i];
                if (adapt == nullptr) continue;
                const ContainerType type = detect_container(source->parameters[i].type);
                if (type.kind == ContainerKind::BOX && owner_handle_target(adapt->target)) {
                    const std::string element =
                        adapt->element.empty() ? type.element : compact_spelling(adapt->element);
                    wrapper_source += fmt::format(
                        "    if p{0}.object.is_null() || (p{0}.mode != 1 && p{0}.mode != 2) {{\n"
                        "{1}"
                        "    }}\n"
                        "    let p{0} = unsafe {{ Box::from_raw(p{0}.object as *mut {2}) }};\n",
                        i, invalid_owner_return, element);
                } else {
                    wrapper_source += fmt::format("    let p{} = {};\n", i,
                        container_adapter_expression(*adapt, type.kind, fmt::format("p{}", i)));
                }
            }
            wrapper_source += "    ";
            std::string call = "crate::" + decl.function + "(";
            for (size_t i = 0; i < source->parameters.size(); ++i) {
                if (i != 0) call += ", ";
                call += fmt::format("p{}", i);
            }
            call += ")";
            if (source->is_unsafe) call = "unsafe { " + call + " }";
            if (return_owner_handle) {
                wrapper_source += "let __amc_value = " + call + ";\n    ";
                wrapper_source += fmt::format(
                    "{} {{ object: Box::into_raw(__amc_value) as *mut core::ffi::c_void, mode: 1, flags: 0, "
                    "destroy: Some({}), module_instance: "
                    "__AMC_MODULE_INSTANCE.load(core::sync::atomic::Ordering::Acquire) }}",
                    return_adapt->target, owner_destroyer_name(return_payload));
            } else if (return_owned_string) {
                wrapper_source += "unsafe {\n    ";
                wrapper_source += "let __amc_value = " + call + ";\n    ";
                wrapper_source += "let __amc_bytes = __amc_value.into_bytes();\n    ";
                wrapper_source += "let __amc_len = __amc_bytes.len();\n    ";
                wrapper_source += "let __amc_header = core::mem::size_of::<usize>() * 2;\n    ";
                wrapper_source += "let __amc_total = __amc_header + __amc_len;\n    ";
                wrapper_source +=
                    "let __amc_layout = core::alloc::Layout::from_size_align_unchecked(__amc_total, 1);\n    ";
                wrapper_source += "let __amc_base = std::alloc::alloc(__amc_layout);\n    ";
                wrapper_source += "if __amc_base.is_null() {{ std::alloc::handle_alloc_error(__amc_layout); }}\n    ";
                wrapper_source += "*(__amc_base as *mut usize) = __amc_len;\n    ";
                wrapper_source += "*((__amc_base as *mut usize).add(1)) = __amc_total;\n    ";
                wrapper_source += "let __amc_data = __amc_base.add(__amc_header);\n    ";
                wrapper_source += "core::ptr::copy_nonoverlapping(__amc_bytes.as_ptr(), __amc_data, __amc_len);\n    ";
                wrapper_source += "core::mem::forget(__amc_bytes);\n    ";
                wrapper_source += "let __amc_object = __amc_data as *mut core::ffi::c_void;\n    ";
                wrapper_source += fmt::format(
                    "{} {{ view: {} {{ data: __amc_data, len: __amc_len as u64, encoding: 0, flags: 0 }}, "
                    "owner: abix_owner_handle {{ object: __amc_object, mode: 1, flags: 0, "
                    "destroy: Some(__amc_owned_str_destroy), module_instance: "
                    "__AMC_MODULE_INSTANCE.load(core::sync::atomic::Ordering::Acquire) }} }}\n    }}",
                    return_adapt->target, return_view);
            } else if (return_owned_span) {
                const std::string element = return_payload;
                wrapper_source += "unsafe {\n    ";
                wrapper_source += "let __amc_value = " + call + ";\n    ";
                wrapper_source += "let __amc_len = __amc_value.len();\n    ";
                wrapper_source += fmt::format("let __amc_align = core::mem::align_of::<{}>();\n    ", element);
                wrapper_source +=
                    "let __amc_header = (2 * core::mem::size_of::<usize>() + __amc_align - 1) / __amc_align * "
                    "__amc_align;\n    ";
                wrapper_source += fmt::format(
                    "let __amc_total = __amc_header + __amc_len * core::mem::size_of::<{}>();\n    ", element);
                wrapper_source +=
                    "let __amc_layout = core::alloc::Layout::from_size_align_unchecked(__amc_total, __amc_align);\n   "
                    " ";
                wrapper_source += "let __amc_base = std::alloc::alloc(__amc_layout);\n    ";
                wrapper_source += "if __amc_base.is_null() {{ std::alloc::handle_alloc_error(__amc_layout); }}\n    ";
                wrapper_source += "*(__amc_base as *mut usize) = __amc_len;\n    ";
                wrapper_source += "*((__amc_base as *mut usize).add(1)) = __amc_total;\n    ";
                wrapper_source +=
                    fmt::format("let __amc_data = __amc_base.add(__amc_header) as *mut {};\n    ", element);
                wrapper_source += "core::ptr::copy_nonoverlapping(__amc_value.as_ptr(), __amc_data, __amc_len);\n    ";
                wrapper_source += "core::mem::forget(__amc_value);\n    ";
                wrapper_source += "let __amc_object = __amc_data as *mut core::ffi::c_void;\n    ";
                wrapper_source += fmt::format(
                    "{} {{ view: {} {{ data: __amc_data, len: __amc_len as u64 }}, "
                    "owner: abix_owner_handle {{ object: __amc_object, mode: 1, flags: 0, "
                    "destroy: Some({}), module_instance: "
                    "__AMC_MODULE_INSTANCE.load(core::sync::atomic::Ordering::Acquire) }} }}\n    }}",
                    return_adapt->target, return_view, owned_span_destroyer_name(element));
            } else if (return_adapt != nullptr && return_kind == ContainerKind::OPTION) {
                const std::string target = return_adapt->target;
                wrapper_source += fmt::format(
                    "match {} {{\n"
                    "        Some(value) => {} {{ discriminant: 1, reserved: 0, "
                    "value: core::mem::MaybeUninit::new(value) }},\n"
                    "        None => {} {{ discriminant: 0, reserved: 0, "
                    "value: core::mem::MaybeUninit::uninit() }},\n"
                    "    }}",
                    call, target, target);
            } else if (return_adapt != nullptr) {
                wrapper_source += "Box::into_raw(" + call + ")";
            } else {
                wrapper_source += call;
            }
            wrapper_source += "\n}\n\n";

            RawFunction wrapper = *source;
            wrapper.name = exported;
            wrapper.extern_c = true;
            wrapper.has_receiver = false;
            for (size_t i = 0; i < parameter_adapts.size(); ++i)
                if (parameter_adapts[i] != nullptr) wrapper.parameters[i].type = tokens_of(parameter_adapts[i]->target);
            if (return_adapt != nullptr) wrapper.return_type = tokens_of(return_adapt->target);
            functions.push_back(std::move(wrapper));
        }
        exposed_names.push_back(exported);
    }

    if (!wrapper_source.empty()) {
        // Owner handles carry the creator's module instance so a Host can
        // associate them with the module it loaded. The Host calls this setter
        // after loading the provider and before creating any owner.
        wrapper_source =
            "static __AMC_MODULE_INSTANCE: core::sync::atomic::AtomicU64 =\n"
            "    core::sync::atomic::AtomicU64::new(0);\n\n"
            "#[export_name = \"amc_module_set_instance\"]\n"
            "pub extern \"C\" fn __amc_set_module_instance(instance: u64) {\n"
            "    __AMC_MODULE_INSTANCE.store(instance, core::sync::atomic::Ordering::Release);\n"
            "}\n\n"
            + wrapper_source;
        if (config.thunks_output.empty()) {
            fmt::print(stderr, "[[rust.expose]] requires a [thunks] output path\n");
            return EXIT_FAILURE;
        }
        llvm::SmallString<256> path(base);
        llvm::sys::path::append(path, config.thunks_output);
        std::error_code ec;
        llvm::raw_fd_ostream out(path, ec, llvm::sys::fs::OF_Text);
        if (ec) {
            fmt::print(stderr, "cannot write thunk source: {}: {}\n", path.str().str(), ec.message());
            return EXIT_FAILURE;
        }
        out << "// Generated by `amc` - explicit Rust export wrappers for [[rust.expose]].\n"
               "// Compile this file as a module in the same crate as the source functions.\n\n";
        out << boundary_source;
        out << wrapper_source;
        out.close();
        if (out.has_error()) {
            fmt::print(stderr, "cannot write thunk source: {}: {}\n", path.str().str(), out.error().message());
            return EXIT_FAILURE;
        }
    }

    std::unordered_map<std::string, std::string> helper_names;
    if (helper.loaded) {
        merge_helper_types(helper, items, helper_names);
        merge_helper_functions(helper, functions, helper_names);
        // The source parser remains an independent implementation. Compare the
        // layouts it derives with the rustc helper for every type both views
        // resolved; the helper layout wins, but a mismatch is a real bug.
        Builder parser_builder(parser_items, {}, target);
        amc::ABIModule parser_module = parser_builder.build(config.symbols, exposed_names);
        parser_module.validation = static_cast<uint32_t>(config.validation);
        if (parser_builder.ok()) {
            const std::string mismatches = cross_validate_helper(helper, parser_module);
            if (!mismatches.empty())
                fmt::print(stderr, "warning: rust helper layout differs from the source parser:\n{}", mismatches);
        }
    }

    Builder builder(std::move(items), std::move(functions), target);
    amc::ABIModule module = builder.build(config.symbols, exposed_names);
    module.validation = static_cast<uint32_t>(config.validation);
    if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
    if (!builder.ok()) {
        fmt::print(stderr, "{}\n", builder.error());
        return EXIT_FAILURE;
    }
    amc::ir::recompute_call_abi(module);
    if (!amc::write_abix(module, output_path, error)) {
        fmt::print(stderr, "{}\n", error);
        return EXIT_FAILURE;
    }

    // Import the ABI entities into Semantic IR and write the sidecar next to
    // the artifact. `synchronize_from_abi` gives every ABI type and function a
    // semantic identity and a direct `abi_type` / `abi_signature` link, so the
    // lowering pass consumes the same facts whether or not the helper ran.
    amc::semantic::SemanticModule semantic;
    semantic.package_name = "rust";
    semantic.rules_version = amc::semantic::semantic_rules_version;
    semantic.rust = helper_rust_semantic(helper);
    amc::semantic::synchronize_from_abi(module, semantic);
    const std::string semantic_path = std::string(output_path) + ".semantic";
    if (!amc::semantic::write_semantic_json(semantic, semantic_path, error)) {
        fmt::print(stderr, "{}\n", error);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

}   // namespace skl::amc::lang::rust

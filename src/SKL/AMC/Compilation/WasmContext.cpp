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
#include "SKL/AMC/Compilation/WasmContext.h"

#include "SKL/AMC/Backend/Wasm/Canonical.h"
#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Backend/Wasm/Wasm.h"
#include "SKL/AMC/Diagnostics/Diagnostics.h"

#include <string>

#include <fmt/format.h>
#include <fmt/ranges.h>

namespace skl::amc::compilation {
namespace {

std::string wasm_type_label(const ABIModule &module, Hash128 id, bool include_names) {
    if (include_names)
        for (const Type &type : module.types)
            if (type.id == id) return type.name;
    return lang::wasm::hash128_contract_string(id);
}

}   // namespace

Json wasm_context_json(const ABIModule &module, bool include_names) {
    lang::wasm::WasmOptions options;
    options.strict = false;
    lang::wasm::WasmContract contract;
    diagnostics::DiagnosticList diagnostics;
    (void)lang::wasm::build_wasm_contract(module, options, contract, diagnostics);

    Json wasm = Json::object();
    wasm.set("wasm_contract_id", lang::wasm::hash128_contract_string(contract.contract_id));
    wasm.set("wasm_profile_version", Json(static_cast<unsigned>(contract.profile_version)));
    wasm.set("wasm_contract_version", Json(static_cast<unsigned>(contract.contract_version)));
    Json features = Json::array();
    for (const std::string &feature : contract.features)
        features.push_back(Json(feature));
    wasm.set("features", std::move(features));
    wasm.set("features_mask", Json(static_cast<unsigned>(lang::wasm::wasm_features_mask(contract.features))));
    wasm.set("guest_pointer_bits", Json(static_cast<unsigned>(contract.guest_pointer_bits)));

    Json types = Json::array();
    for (const auto &type : contract.types)
        types.push_back(Json(wasm_type_label(module, type.type_id, include_names)));
    wasm.set("types", std::move(types));

    Json functions = Json::array();
    for (const auto &function : contract.functions) {
        Json item = Json::object();
        if (include_names) item.set("name", function.name);
        item.set("signature", lang::wasm::hash128_contract_string(function.signature));
        functions.push_back(std::move(item));
    }
    wasm.set("functions", std::move(functions));

    Json interfaces = Json::array();
    for (const auto &interface : contract.interfaces) {
        Json item = Json::object();
        item.set("id", lang::wasm::hash128_contract_string(interface.id));
        item.set("version", Json(static_cast<unsigned>(interface.version)));
        item.set("method_count", Json(static_cast<unsigned>(interface.methods.size())));
        interfaces.push_back(std::move(item));
    }
    wasm.set("interfaces", std::move(interfaces));

    Json events = Json::array();
    for (const auto &event : contract.events) {
        Json item = Json::object();
        item.set("event_id", Json(static_cast<unsigned>(event.event_id)));
        if (include_names) item.set("name", event.name);
        events.push_back(std::move(item));
    }
    wasm.set("events", std::move(events));

    Json rejected = Json::array();
    for (const auto &diagnostic : diagnostics) {
        Json item = Json::object();
        item.set("code", diagnostic.code);
        item.set("severity", diagnostics::severity_name(diagnostic.severity));
        item.set("message", diagnostic.message);
        if (!diagnostic.file.empty()) item.set("file", diagnostic.file);
        if (diagnostic.line != 0) item.set("line", Json(static_cast<unsigned>(diagnostic.line)));
        if (diagnostic.column != 0) item.set("column", Json(static_cast<unsigned>(diagnostic.column)));
        rejected.push_back(std::move(item));
    }
    wasm.set("rejected", std::move(rejected));
    return wasm;
}

std::string wasm_context_llm(const ABIModule &module, bool include_names) {
    lang::wasm::WasmOptions options;
    options.strict = false;
    lang::wasm::WasmContract contract;
    diagnostics::DiagnosticList diagnostics;
    (void)lang::wasm::build_wasm_contract(module, options, contract, diagnostics);

    std::string out = "\n## WASM projection\n";
    out += fmt::format("wasm_contract_id: {}\n", lang::wasm::hash128_contract_string(contract.contract_id));
    out += fmt::format("profile: {} contract: {} guest_pointer_bits: {} features: {}\n", contract.profile_version,
        contract.contract_version, contract.guest_pointer_bits, fmt::join(contract.features, ","));

    out += "safe functions:\n";
    if (contract.functions.empty()) out += "  (none)\n";
    for (const auto &function : contract.functions)
        out += fmt::format(
            "  - {}\n", include_names ? function.name : lang::wasm::hash128_contract_string(function.signature));

    out += "safe types:\n";
    if (contract.types.empty()) out += "  (none)\n";
    for (const auto &type : contract.types)
        out += fmt::format("  - {}\n", wasm_type_label(module, type.type_id, include_names));

    if (!diagnostics.empty()) {
        out += "rejected/unsafe:\n";
        for (const auto &diagnostic : diagnostics)
            out += fmt::format("  - {}: {}\n", diagnostic.code, diagnostic.message);
    }
    return out;
}

}   // namespace skl::amc::compilation

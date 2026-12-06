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
#include "SKL/AMC/Backend/Wasm/Wasm.h"

#include "SKL/AMC/Backend/Wasm/Canonical.h"
#include "SKL/AMC/Backend/Wasm/Classify.h"
#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Backend/Wasm/Bridge.h"
#include "SKL/AMC/Backend/Wasm/RustGuest.h"

#include <fmt/format.h>

namespace skl::amc::lang::wasm {

bool build_wasm_contract(const ABIModule &module, const WasmOptions &options, WasmContract &contract,
    diagnostics::DiagnosticList &diagnostics) {
    if (options.profile_version != kProfileVersion) {
        diagnostics::add_error(diagnostics, "wasm.mismatch.profile_version", "backend",
            fmt::format(
                "unknown wasm_profile_version {}; this build supports {}", options.profile_version, kProfileVersion));
        return false;
    }
    if (options.contract_version != kContractVersion) {
        diagnostics::add_error(diagnostics, "wasm.mismatch.contract_version", "backend",
            fmt::format("unknown wasm_contract_version {}; this build supports {}", options.contract_version,
                kContractVersion));
        return false;
    }

    ClassifyOptions classify;
    classify.profile_version = options.profile_version;
    classify.contract_version = options.contract_version;
    classify.strict = options.strict;
    if (!classify_wasm_contract(module, classify, contract, diagnostics)) return false;

    sort_wasm_contract(contract);
    contract.host_abi_id = options.host_abi_id.value_or(abi_hash(module));
    contract.host_image_id = options.host_image_id.value_or(Hash128{});
    contract.contract_id = compute_wasm_contract_id(contract);
    return true;
}

bool generate_wasm(const ABIModule &module, const WasmOptions &options, WasmOutput &output,
    diagnostics::DiagnosticList &diagnostics, std::string &error) {
    error.clear();
    if (options.guest != "rust") {
        error = fmt::format("wasm guest '{}' is not supported; expected rust", options.guest);
        return false;
    }
    if (options.runtime != "user" && options.runtime != "wamr") {
        error = fmt::format("wasm runtime '{}' is not supported; expected user or wamr", options.runtime);
        return false;
    }
    if (!build_wasm_contract(module, options, output.contract, diagnostics)) {
        if (error.empty()) error = "WASM contract generation failed";
        return false;
    }
    output.contract_json = render_wasm_contract_json(output.contract);

    if (!options.contract_only) {
        RustGuestOptions guest_options;
        RustGuestFiles guest_files;
        if (!generate_rust_guest(module, output.contract, guest_options, guest_files, error)) {
            if (error.empty()) error = "WASM guest SDK generation failed";
            return false;
        }
        output.guest_rust = std::move(guest_files.lib_rs);
        output.guest_cargo = std::move(guest_files.cargo_toml);

        if (options.emit_bridge) {
            BridgeOptions bridge_options;
            bridge_options.runtime = options.runtime;
            bridge_options.capabilities = options.capabilities;
            BridgeFiles bridge_files;
            if (!generate_bridge(module, output.contract, bridge_options, bridge_files, error)) {
                if (error.empty()) error = "WASM bridge generation failed";
                return false;
            }
            output.bridge_header = std::move(bridge_files.header);
            output.bridge_source = std::move(bridge_files.source);
            output.bridge_runtime_header = std::move(bridge_files.runtime_header);
            output.bridge_runtime_readme = std::move(bridge_files.runtime_readme);
            output.bridge_wamr = std::move(bridge_files.wamr_adapter);
            output.bridge_manifest = std::move(bridge_files.manifest);
        }
    }
    return true;
}

}   // namespace skl::amc::lang::wasm

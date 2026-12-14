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

#include "SKL/AMC/Backend/Wasm/AssemblyScriptGuest.h"
#include "SKL/AMC/Backend/Wasm/Bridge.h"
#include "SKL/AMC/Backend/Wasm/CGuest.h"
#include "SKL/AMC/Backend/Wasm/Canonical.h"
#include "SKL/AMC/Backend/Wasm/Classify.h"
#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Backend/Wasm/RustGuest.h"
#include "SKL/AMC/Backend/Wasm/TypeScriptGuest.h"

#include <algorithm>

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
    classify.nested_records =
        (options.features.size() != 0 && wasm_features_mask(options.features) & kWasmFeatureNestedRecords) != 0;
    if (!classify_wasm_contract(module, classify, contract, diagnostics)) return false;

    std::vector<std::string> features = options.features;
    uint32_t feature_mask = 0;
    std::string feature_error;
    if (!normalize_wasm_features(features, feature_mask, feature_error)) {
        diagnostics::add_error(diagnostics, "wasm.unsupported.feature", "backend", feature_error);
        return false;
    }
    // `copy-in-out` is the base feature; selecting an extension must not drop
    // it from the contract identity.
    if ((feature_mask & kWasmFeatureCopyInOut) == 0) {
        features.insert(features.begin(), "copy-in-out");
        feature_mask |= kWasmFeatureCopyInOut;
    }
    if (options.guest_pointer_bits != 32 && options.guest_pointer_bits != 64) {
        diagnostics::add_error(diagnostics, "wasm.unsupported.pointer_bits", "backend",
            fmt::format("guest_pointer_bits is {}; expected 32 or 64", options.guest_pointer_bits));
        return false;
    }
    const bool wants_64 = (feature_mask & kWasmFeatureWasm64) != 0;
    if (!wants_64 && options.guest_pointer_bits == 64) {
        diagnostics::add_error(diagnostics, "wasm.unsupported.feature", "backend",
            "guest_pointer_bits = 64 requires --wasm-feature wasm64");
        return false;
    }
    // `wasm64` is a feature, not a target: selecting it makes the guest pointer
    // width 64 while the host artifact keeps target.pointer_bits = 64.
    const uint32_t guest_pointer_bits = wants_64 ? 64u : options.guest_pointer_bits;
    // WAMC-12/13 add shared-memory and async-events; WAMC-14 adds nested
    // records, fixed arrays and optional fields; WAMC-15 evaluates wasm64.
    constexpr uint32_t kGeneratedFeatures = kWasmFeatureCopyInOut
                                          | kWasmFeatureSharedMemory
                                          | kWasmFeatureAsyncEvents
                                          | kWasmFeatureNestedRecords
                                          | kWasmFeatureWasm64;
    if ((feature_mask & ~kGeneratedFeatures) != 0) {
        diagnostics::add_error(diagnostics, "wasm.unsupported.feature", "backend",
            "this AMC build generates copy-in-out, shared-memory, async-events, nested-records and wasm64 only");
        return false;
    }
    contract.features = std::move(features);
    contract.guest_pointer_bits = guest_pointer_bits;
    if (wants_64) {
        diagnostics::Diagnostic warning;
        warning.severity = diagnostics::Severity::WARNING;
        warning.code = "wasm.wasm64.experimental";
        warning.stage = "backend";
        warning.message =
            "wasm64 is experimental: canonical regions stay u32-bounded and the host runtime must support 64-bit "
            "guest pointers";
        diagnostics.push_back(std::move(warning));
    }

    // A shared-span descriptor is only legal when the contract advertises the
    // shared-memory feature. Otherwise the same flat record would silently
    // lose its lifetime contract.
    bool uses_shared_span = false;
    for (const WasmType &type : contract.types) {
        for (const auto &abi_type : module.types)
            if (abi_type.id == type.type_id && abi_type.name == "abix_wasm_shared_span") uses_shared_span = true;
    }
    if (uses_shared_span && (feature_mask & kWasmFeatureSharedMemory) == 0) {
        diagnostics::add_error(diagnostics, "wasm.unsupported.shared_memory", "backend",
            "abix_wasm_shared_span requires --wasm-feature shared-memory");
        return false;
    }

    sort_wasm_contract(contract);
    contract.host_abi_id = options.host_abi_id.value_or(abi_hash(module));
    contract.host_image_id = options.host_image_id.value_or(Hash128{});
    contract.contract_id = compute_wasm_contract_id(contract);
    return true;
}

namespace {

bool select_guests(const std::vector<std::string> &requested, std::vector<std::string> &selected, std::string &error) {
    selected.clear();
    for (const std::string &guest : requested) {
        if (guest == "all") {
            for (const char *name : {"rust", "c", "assemblyscript", "typescript"})
                if (std::find(selected.begin(), selected.end(), name) == selected.end()) selected.push_back(name);
            continue;
        }
        if (guest != "rust" && guest != "c" && guest != "assemblyscript" && guest != "typescript") {
            error = fmt::format(
                "wasm guest '{}' is not supported; expected rust, c, assemblyscript, typescript or all", guest);
            return false;
        }
        if (std::find(selected.begin(), selected.end(), guest) == selected.end()) selected.push_back(guest);
    }
    if (selected.empty()) selected.push_back("rust");
    // Stable output order, independent of the order in which the user passed
    // --wasm-guest.
    std::vector<std::string> ordered;
    for (const char *name : {"rust", "c", "assemblyscript", "typescript"})
        if (std::find(selected.begin(), selected.end(), name) != selected.end()) ordered.push_back(name);
    selected = std::move(ordered);
    return true;
}

}   // namespace

bool generate_wasm(const ABIModule &module, const WasmOptions &options, WasmOutput &output,
    diagnostics::DiagnosticList &diagnostics, std::string &error) {
    error.clear();
    if (options.runtime != "user" && options.runtime != "wamr") {
        error = fmt::format("wasm runtime '{}' is not supported; expected user or wamr", options.runtime);
        return false;
    }
    std::vector<std::string> guests;
    if (!select_guests(options.guests, guests, error)) return false;
    if (!build_wasm_contract(module, options, output.contract, diagnostics)) {
        if (error.empty()) error = "WASM contract generation failed";
        return false;
    }
    output.contract_json = render_wasm_contract_json(output.contract);

    if (!options.contract_only) {
        for (const std::string &guest : guests) {
            if (guest == "rust") {
                RustGuestOptions guest_options;
                RustGuestFiles guest_files;
                if (!generate_rust_guest(module, output.contract, guest_options, guest_files, error)) {
                    if (error.empty()) error = "WASM guest SDK generation failed";
                    return false;
                }
                output.guest_rust = std::move(guest_files.lib_rs);
                output.guest_cargo = std::move(guest_files.cargo_toml);
            } else if (guest == "c") {
                CGuestOptions guest_options;
                CGuestFiles guest_files;
                if (!generate_c_guest(module, output.contract, guest_options, guest_files, error)) {
                    if (error.empty()) error = "WASM C guest SDK generation failed";
                    return false;
                }
                output.guest_c_header = std::move(guest_files.header);
                output.guest_c_source = std::move(guest_files.source);
            } else if (guest == "assemblyscript") {
                AssemblyScriptGuestOptions guest_options;
                AssemblyScriptGuestFiles guest_files;
                if (!generate_assemblyscript_guest(module, output.contract, guest_options, guest_files, error)) {
                    if (error.empty()) error = "WASM AssemblyScript guest SDK generation failed";
                    return false;
                }
                output.guest_as_source = std::move(guest_files.source);
                output.guest_as_config = std::move(guest_files.asconfig);
                output.guest_as_package = std::move(guest_files.package_json);
            } else if (guest == "typescript") {
                TypeScriptGuestOptions guest_options;
                TypeScriptGuestFiles guest_files;
                if (!generate_typescript_guest(module, output.contract, guest_options, guest_files, error)) {
                    if (error.empty()) error = "WASM TypeScript guest SDK generation failed";
                    return false;
                }
                output.guest_ts_types = std::move(guest_files.types);
                output.guest_ts_runtime = std::move(guest_files.runtime);
                output.guest_ts_package = std::move(guest_files.package_json);
            }
        }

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

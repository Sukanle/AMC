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
#pragma once

#include "SKL/AMC/Backend/Wasm/Classify.h"
#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Diagnostics/Diagnostics.h"
#include "SKL/AMC/Export.h"

#include <optional>
#include <string>
#include <vector>

namespace skl::amc::lang::wasm {

// v0.5.x generation options. Guest/bridge products arrive in v0.5.2; this
// version writes only the `.wasmcontract` sidecar.
struct WasmOptions {
    uint32_t profile_version = kProfileVersion;
    uint32_t contract_version = kContractVersion;
    bool strict = true;
    bool contract_only = false;
    bool emit_bridge = true;
    // Guest SDKs to emit. `all` is expanded by `generate_wasm`. The default
    // keeps the historical Rust-only output.
    std::vector<std::string> guests{"rust"};
    std::string runtime = "user";
    // Host provenance. `host_abi_id` defaults to `abi_hash(module)`; the image
    // id comes from `<artifact>.meta` when it exists.
    std::optional<Hash128> host_abi_id;
    std::optional<Hash128> host_image_id;
    // ABIX WASM v1 feature names. The default is the base copy-in-out
    // profile; the other features are reserved for the WAMC-12/13/14
    // generators.
    std::vector<std::string> features{"copy-in-out"};
    uint32_t guest_pointer_bits = 32;
    std::vector<std::string> capabilities;
};

struct WasmOutput {
    WasmContract contract;
    std::string contract_json;
    std::string guest_rust;              // guest/rust/amc_wasm.rs
    std::string guest_cargo;             // guest/rust/Cargo.toml
    std::string guest_c_header;          // guest/c/amc_wasm.h
    std::string guest_c_source;          // guest/c/amc_wasm.c
    std::string guest_as_source;         // guest/assemblyscript/amc_wasm.ts
    std::string guest_as_config;         // guest/assemblyscript/asconfig.json
    std::string guest_as_package;        // guest/assemblyscript/package.json
    std::string guest_ts_types;          // guest/typescript/amc_wasm.d.ts
    std::string guest_ts_runtime;        // guest/typescript/amc_wasm.js
    std::string guest_ts_package;        // guest/typescript/package.json
    std::string bridge_header;           // bridge/amc_wasm_bridge.h
    std::string bridge_source;           // bridge/amc_wasm_bridge.cpp
    std::string bridge_runtime_header;   // bridge/amc_wasm_runtime.h
    std::string bridge_runtime_readme;   // bridge/amc_wasm_runtime.md
    std::string bridge_wamr;             // bridge/amc_wasm_wamr.cpp (wamr only)
    std::string bridge_manifest;         // bridge/amc_wasm_manifest.json
};

// Build the contract, including `host_abi_id`/`host_image_id` and the computed
// `wasm_contract_id`. Unknown profile/contract versions and unsafe entities are
// errors in strict mode.
SKL_AMC_API bool build_wasm_contract(const ABIModule &module, const WasmOptions &options, WasmContract &contract,
    diagnostics::DiagnosticList &diagnostics);

// v0.5.x entry point: validate the options, build the contract, render the
// sidecar and, unless `contract_only`, add the deferred guest/bridge warning.
SKL_AMC_API bool generate_wasm(const ABIModule &module, const WasmOptions &options, WasmOutput &output,
    diagnostics::DiagnosticList &diagnostics, std::string &error);

}   // namespace skl::amc::lang::wasm

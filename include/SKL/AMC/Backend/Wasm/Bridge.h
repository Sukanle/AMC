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

#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"

#include <string>
#include <vector>

namespace skl::amc::lang::wasm {

struct BridgeOptions {
    // `user` keeps the bridge runtime-agnostic and emits the adapter contract
    // only; `wamr` additionally emits the reference WAMR adapter. AMC never
    // links or vendors a runtime.
    std::string runtime = "user";
    std::vector<std::string> capabilities;
};

struct BridgeFiles {
    std::string header;           // bridge/amc_wasm_bridge.h
    std::string source;           // bridge/amc_wasm_bridge.cpp
    std::string runtime_header;   // bridge/amc_wasm_runtime.h
    std::string runtime_readme;   // bridge/amc_wasm_runtime.md
    std::string wamr_adapter;     // bridge/amc_wasm_wamr.cpp (wamr only)
    std::string manifest;         // bridge/amc_wasm_manifest.json
};

// Emit the runtime-agnostic host bridge core: canonical region I/O, function
// dispatch, handle table with generation checks, capability gate and EPCD
// error mapping. The WAMR adapter is emitted separately and only compiles when
// `AMC_WASM_RUNTIME_WAMR` is defined.
SKL_AMC_API bool generate_bridge(const ABIModule &module, const WasmContract &contract, const BridgeOptions &options,
    BridgeFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

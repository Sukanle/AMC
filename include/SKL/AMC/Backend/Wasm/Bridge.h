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
    std::string runtime = "wamr";
    std::vector<std::string> capabilities;
};

struct BridgeFiles {
    std::string header;         // bridge/amc_wasm_bridge.h
    std::string source;         // bridge/amc_wasm_bridge.cpp
    std::string wamr_adapter;   // bridge/amc_wasm_wamr.cpp (guarded)
    std::string manifest;       // bridge/amc_wasm_manifest.json
};

// Emit the runtime-agnostic host bridge core: canonical region I/O, function
// dispatch, handle table with generation checks, capability gate and EPCD
// error mapping. The WAMR adapter is emitted separately and only compiles when
// `AMC_WASM_RUNTIME_WAMR` is defined.
SKL_AMC_API bool generate_bridge(const ABIModule &module, const WasmContract &contract, const BridgeOptions &options,
    BridgeFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

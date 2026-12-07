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

namespace skl::amc::lang::wasm {

struct AssemblyScriptGuestOptions {
    std::string module_name = "amc_wasm";
    std::string package_version = "0.1.0";
};

struct AssemblyScriptGuestFiles {
    std::string source;         // guest/assemblyscript/amc_wasm.ts
    std::string asconfig;       // guest/assemblyscript/asconfig.json
    std::string package_json;   // guest/assemblyscript/package.json
};

// Emit the AssemblyScript guest SDK: canonical little-endian codec, typed
// wrappers over `amc_wasm_call`, EPCD results, record classes and the
// `on_event` export. AssemblyScript is the typed guest path; it is not a
// JavaScript runtime.
SKL_AMC_API bool generate_assemblyscript_guest(const ABIModule &module, const WasmContract &contract,
    const AssemblyScriptGuestOptions &options, AssemblyScriptGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

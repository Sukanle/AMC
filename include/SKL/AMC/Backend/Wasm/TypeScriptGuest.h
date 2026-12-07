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

struct TypeScriptGuestOptions {
    std::string module_name = "amc_wasm";
    std::string package_version = "0.1.0";
};

struct TypeScriptGuestFiles {
    std::string types;          // guest/typescript/amc_wasm.d.ts
    std::string runtime;        // guest/typescript/amc_wasm.js
    std::string package_json;   // guest/typescript/package.json
};

// Emit the TypeScript declaration file and the ESM JavaScript runtime helper.
// This is the typed AI/IDE and host-side JavaScript path; it does not claim a
// JavaScript guest runtime. The helper encodes/decodes the canonical values and
// delegates the actual call to a user-provided transport.
SKL_AMC_API bool generate_typescript_guest(const ABIModule &module, const WasmContract &contract,
    const TypeScriptGuestOptions &options, TypeScriptGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

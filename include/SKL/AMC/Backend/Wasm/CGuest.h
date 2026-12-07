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

#include <cstdint>
#include <string>

namespace skl::amc::lang::wasm {

struct CGuestOptions {
    // Prefix for the generated C symbols and the include guard.
    std::string prefix = "amc_wasm";
    // Static input/output region size. The guest SDK never allocates.
    uint32_t buffer_size = 64u * 1'024u;
};

struct CGuestFiles {
    std::string header;   // guest/c/amc_wasm.h
    std::string source;   // guest/c/amc_wasm.c
};

// Emit the wasm32 C guest SDK: canonical little-endian encode/decode helpers,
// typed wrappers over the single `amc_wasm_call` import, EPCD status, handle
// helpers and a weak `on_event` export. The SDK is freestanding: it includes
// only <stdint.h>, <stddef.h> and <stdbool.h> and uses caller-visible static
// buffers.
SKL_AMC_API bool generate_c_guest(const ABIModule &module, const WasmContract &contract, const CGuestOptions &options,
    CGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

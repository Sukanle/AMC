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

#include "SKL/AMC/Export.h"

#include <cstdint>

namespace skl::amc::wasm {

struct RuntimeConfig {
    uint32_t stack_size = 64 * 1'024;
    uint32_t heap_size = 64 * 1'024;
};

// True when AMC was built with a WASM runtime adapter enabled. The generated
// bridge is runtime-agnostic; `bridge/amc_wasm_wamr.cpp` is the optional WAMR
// adapter and is compiled by the host when WAMR is available.
SKL_AMC_API bool runtime_available();

// `"wamr"` when enabled, `"none"` otherwise. The manifest always records the
// requested runtime; this reports what the current AMC build can host.
SKL_AMC_API const char *runtime_name();

}   // namespace skl::amc::wasm

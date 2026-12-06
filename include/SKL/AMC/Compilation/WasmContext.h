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

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"
#include "SKL/AMC/Support/Json.h"

#include <string>

namespace skl::amc::compilation {

// WASM-safe subset facts for `amc context`. The context command is a Query
// consumer; the classifier lives in Backend, so Compilation is the bridge that
// is allowed to depend on Backend.
SKL_AMC_API Json wasm_context_json(const ABIModule &module, bool include_names);
SKL_AMC_API std::string wasm_context_llm(const ABIModule &module, bool include_names);

}   // namespace skl::amc::compilation

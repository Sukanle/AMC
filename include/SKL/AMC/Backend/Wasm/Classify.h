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

#include "SKL/AMC/Backend/Wasm/Canonical.h"
#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Diagnostics/Diagnostics.h"
#include "SKL/AMC/Export.h"

#include <cstdint>

namespace skl::amc::lang::wasm {

struct ClassifyOptions {
    uint32_t profile_version = kProfileVersion;
    uint32_t contract_version = kContractVersion;
    // Fail closed on any exported entity outside the WASM-safe subset. The
    // non-strict mode is diagnostic only: unsafe entities are skipped with a
    // warning and the safe subset still produces a contract.
    bool strict = true;
    // `nested-records` feature: allow nested POD records, fixed arrays and
    // abix_optional<T> fields. Pointers and dynamic views stay rejected.
    bool nested_records = false;
};

// Filter an ABIX module down to the WASM-safe contract. The exported surface is
// `module.symbols` (falling back to all free functions when the artifact has no
// symbol table), plus every declared interface.
//
// Returns false only when the diagnostic list contains errors. The contract
// body is still filled in non-strict mode with the safe subset.
SKL_AMC_API bool classify_wasm_contract(const ABIModule &module, const ClassifyOptions &options, WasmContract &contract,
    diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::lang::wasm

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
#ifndef AMC_IR_COMPATIBILITY_H
#define AMC_IR_COMPATIBILITY_H

#include "SKL/AMC/Export.h"
#include "SKL/AMC/IR/Verify.h"

#include <string>

namespace skl::amc::ir {

// Stable IR-layer policy facade. Query and Pass consume this instead of
// depending on one another; the implementation remains in Core/Verify.
using CompatibilityResult = amc::VerifyResult;
using CompatibilityChange = amc::VerifyChange;

SKL_AMC_API bool compare_contracts(
    const ABIModule &contract, const ABIModule &implementation, CompatibilityResult &result, std::string &error);

}   // namespace skl::amc::ir

#endif   // AMC_IR_COMPATIBILITY_H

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
#ifndef AMC_IR_TYPE_MAPPING_H
#define AMC_IR_TYPE_MAPPING_H

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"

#include <string>

namespace skl::amc::ir {

// Stable IR-layer policy facade for source->target type mapping. The matching
// implementation remains in Core/Core; Pass/TypeMapping adds diagnostics.
SKL_AMC_API bool build_type_mapping(
    const ABIModule &source, const ABIModule &target, ABIModule &report, std::string &error);

}   // namespace skl::amc::ir

#endif   // AMC_IR_TYPE_MAPPING_H

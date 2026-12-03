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
#ifndef AMC_ADAPTER_H
#define AMC_ADAPTER_H

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"

#include <string>

namespace skl::amc {

// Options controlling what `amc adapter` emits.
struct AdapterOptions {
    // Emit `abix::adapter<Source, Target>` specializations on the generated C++
    // projection types (`<namespace>::<symbol>_ABIX`). Requires the projection
    // header to be included before the adapter, guarded by ABIX_ADAPTER_TYPED.
    bool typed = false;
    std::string typed_namespace = "skl::amc::generated";
    // Emit a C ABI shim (`abix_adapter_apply`) so the generated adapter can be
    // compiled into a standalone shared library.
    bool shim = false;
};

// AI-PA: generate a standalone C++ ABI adapter from a compatibility report.
//
// `report` is the output of build_compatibility(source, target, report): its
// `maps` carry the field-level mapping (copy_field / add_default / skip_field /
// convert_int / convert_float). The generated header applies each mapping from
// raw source memory to raw target memory, so it works without the C++
// projections being present. Integer and floating-point widening/narrowing are
// emitted as casts; unsignedness is not tracked by the model, so casts go
// through signed intermediates.
SKL_AMC_API std::string generate_adapter(const ABIModule &source, const ABIModule &target, const ABIModule &report,
    const AdapterOptions &options, std::string &error);

// Convenience overload using the default options (no typed specializations).
inline std::string generate_adapter(
    const ABIModule &source, const ABIModule &target, const ABIModule &report, std::string &error) {
    return generate_adapter(source, target, report, AdapterOptions{}, error);
}

// C identifier for a qualified ABIX name (`a::B` -> `a_B`).
SKL_AMC_API std::string adapter_symbol(std::string_view name);

}   // namespace skl::amc

#endif

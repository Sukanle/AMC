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
#ifndef AMC_QUERY_COVERAGE_H
#define AMC_QUERY_COVERAGE_H

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace skl::amc::query {

// Surface coverage: compare the ABI an artifact declares with the exports a
// compiled binary actually carries.
//
// `amc diff` only compares two `.abix` files, so a symbol that was never
// declared (`[[import]].symbols`, `[[expose]]`, a whole header missing from
// `[[import]].files`) is invisible to it. The binary's dynamic symbol table is
// the ground truth for "what the ABI actually is"; this model reports what the
// binary exports that the artifact does not declare.
//
// Evidence sources:
//   * the dynamic symbol table (`.dynsym` / Mach-O exports / PE exports) for
//     functions, plus `vtable` / `typeinfo` symbols as type evidence;
//   * optionally `.debug_info`: linkage-named functions and variables, which
//     also covers binaries built with hidden visibility.
//
// Variables are not modelled by `.abix`, so data symbols are ignored except for
// the type evidence above.
enum class SurfaceKind : uint32_t {
    FUNCTION,
    TYPE,
};

SKL_AMC_API const char *surface_kind_name(SurfaceKind kind) noexcept;

// One observed symbol, with the name used for matching.
struct SurfaceItem {
    SurfaceKind kind = SurfaceKind::FUNCTION;
    std::string symbol;   // raw (mangled) name when known; empty for type evidence
    std::string name;     // demangled / qualified name used for matching
    std::string origin;   // binary path, or the binary path with a ":dwarf" suffix
};

struct SurfaceCoverageOptions {
    // Additionally read linkage-named functions from `.debug_info`. This finds
    // exports that the dynamic symbol table misses (hidden visibility, static
    // archives), at the cost of requiring a -g build.
    bool use_dwarf = false;
    // Keep `std::` / `__gnu_cxx::` / `__cxxabiv1::` symbols. Off by default:
    // they are toolchain instantiations, not the provider's declared surface.
    bool include_std = false;
    // Substring filters applied to the raw and demangled names.
    std::vector<std::string> ignore;
};

struct SurfaceCoverage {
    std::string artifact_path;
    std::vector<std::string> binaries;
    bool dwarf_used = false;

    std::size_t declared_functions = 0;
    std::size_t declared_types = 0;
    std::size_t binary_functions = 0;
    std::size_t binary_types = 0;
    std::size_t covered_functions = 0;
    std::size_t covered_types = 0;

    // Exported by the binary but not declared by the artifact: the drift the
    // gate exists for.
    std::vector<SurfaceItem> undeclared_functions;
    std::vector<SurfaceItem> undeclared_types;

    // Declared by the artifact but not observed in the binary. Informational:
    // inline and never-emitted functions land here.
    std::vector<SurfaceItem> missing_functions;

    [[nodiscard]] bool consistent() const noexcept { return undeclared_functions.empty() && undeclared_types.empty(); }
};

// Reads one binary's exported surface. `path` may be a shared library, an
// executable, a relocatable object or a static archive. Results are appended to
// `items`; an unreadable binary is reported through `error`.
SKL_AMC_API bool collect_binary_surface(const std::string &path, const SurfaceCoverageOptions &options,
    std::vector<SurfaceItem> &items, std::string &error);

// Compares the artifact's declared surface with the collected binary items.
SKL_AMC_API bool compare_surface(
    const ABIModule &module, const std::vector<SurfaceItem> &binary, SurfaceCoverage &report, std::string &error);

SKL_AMC_API void surface_coverage_to_text(const SurfaceCoverage &report, std::string &output);
SKL_AMC_API void surface_coverage_to_json(const SurfaceCoverage &report, std::string &output);

}   // namespace skl::amc::query

#endif   // AMC_QUERY_COVERAGE_H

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
//     also covers binaries built with hidden visibility;
//   * optionally a Windows PDB: the public symbols plus the TPI type records,
//     which is the CodeView counterpart of `--dwarf` for PE/COFF images.
//
// Variables are not modelled by `.abix`, so data symbols are ignored except for
// the type evidence above.
enum class SurfaceKind : uint32_t {
    FUNCTION,
    TYPE,
};

// Overall result of the coverage gate. `no-evidence` is distinct from `drift`:
// the binary exposed no functions at all, so the declared surface could not be
// checked rather than being proven absent. A caller must not treat that as
// "covered" by default.
enum class CoverageStatus : uint32_t {
    COVERED,
    DRIFT,
    NO_EVIDENCE,
};

inline const char *coverage_status_name(CoverageStatus status) noexcept {
    switch (status) {
        case CoverageStatus::COVERED:     return "covered";
        case CoverageStatus::DRIFT:       return "drift";
        case CoverageStatus::NO_EVIDENCE: return "no-evidence";
    }
    return "drift";
}

SKL_AMC_API const char *surface_kind_name(SurfaceKind kind) noexcept;

// One observed symbol, with the name used for matching.
struct SurfaceItem {
    SurfaceKind kind = SurfaceKind::FUNCTION;
    std::string symbol;   // raw (mangled) name when known; empty for type evidence
    std::string name;     // demangled / qualified name used for matching
    std::string origin;   // binary path, or the binary path with a ":dwarf" suffix
};

// One field in a layout, normalized so the artifact and DWARF can be compared.
// `bit_size == 0` means an ordinary field at `byte_offset`; otherwise the field
// is a bit-field at the absolute `bit_offset` with `bit_size` bits.
struct LayoutField {
    std::string name;
    uint64_t byte_offset = 0;
    uint64_t bit_offset = 0;
    uint64_t bit_size = 0;
    uint64_t byte_size = 0;   // size of the field's type; 0 when unknown
    bool has_byte_offset = false;
    bool has_bit_offset = false;
};

// A type definition observed in debug info (DWARF `.debug_info` or a PDB TPI
// stream). The artifact's own records are normalized into the same shape by
// `compare_layouts`.
struct LayoutType {
    std::string name;
    std::string origin;   // binary path with a ":dwarf" or ":pdb" suffix
    uint64_t size = 0;
    uint64_t align = 0;
    bool has_size = false;
    bool has_align = false;
    std::vector<LayoutField> fields;
};

// One declared type compared with the definition observed in debug info.
struct LayoutComparison {
    std::string type;
    std::string origin;
    bool observed = false;
    uint64_t artifact_size = 0, artifact_align = 0;
    uint64_t observed_size = 0, observed_align = 0;
    bool has_observed_size = false;
    bool has_observed_align = false;
    bool size_matches = true;
    bool align_matches = true;
    std::vector<std::string> issues;

    [[nodiscard]] bool ok() const noexcept { return observed && size_matches && align_matches && issues.empty(); }
};

struct SurfaceCoverageOptions {
    // Additionally read linkage-named functions from `.debug_info`. This finds
    // exports that the dynamic symbol table misses (hidden visibility, static
    // archives), at the cost of requiring a -g build.
    bool use_dwarf = false;
    // Additionally read public symbols and type layouts from a Windows PDB.
    // PDB/CodeView is only present for PE/COFF images; a binary without one is
    // reported as missing debug info, exactly like an ELF binary without
    // `.debug_info`.
    bool use_pdb = false;
    // Explicit PDB path. When empty, the PDB referenced by the image's CodeView
    // debug directory is located next to the binary.
    std::string pdb_path;
    // Additionally read type layouts from debug info and compare them with the
    // artifact. Implies `use_dwarf` and `use_pdb`.
    bool verify_layouts = false;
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
    bool pdb_used = false;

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

    // Gate policy copied from the command line. `strict` turns a declared but
    // unobserved function or record into drift; `allow_empty` accepts a binary
    // that exposes no functions at all.
    bool strict = false;
    bool allow_empty = false;

    // Layout comparison (only when `verify_layouts` was requested).
    bool layouts_used = false;
    std::size_t declared_layouts = 0;   // source-declared records/aliases/enums
    std::size_t compared_layouts = 0;   // observed in debug info (DWARF or PDB)
    std::size_t matched_layouts = 0;
    std::size_t mismatched_layouts = 0;
    std::size_t missing_layouts = 0;   // declared, no DWARF definition
    std::vector<LayoutComparison> layouts;

    [[nodiscard]] bool consistent() const noexcept { return undeclared_functions.empty() && undeclared_types.empty(); }
    [[nodiscard]] bool layouts_consistent() const noexcept { return mismatched_layouts == 0; }
    [[nodiscard]] bool layouts_complete() const noexcept { return missing_layouts == 0; }
    // The binary exposes no functions, so the declared surface could not be
    // checked. `--allow-empty` is the explicit opt-out.
    [[nodiscard]] bool no_evidence() const noexcept {
        return declared_functions > 0 && binary_functions == 0 && !allow_empty;
    }
    [[nodiscard]] bool drift() const noexcept {
        const bool layout_drift = layouts_used && !layouts_consistent();
        const bool missing_drift = strict && (!missing_functions.empty() || (layouts_used && !layouts_complete()));
        return !consistent() || layout_drift || missing_drift;
    }
    [[nodiscard]] CoverageStatus result() const noexcept {
        if (no_evidence()) return CoverageStatus::NO_EVIDENCE;
        return drift() ? CoverageStatus::DRIFT : CoverageStatus::COVERED;
    }
};

// Reads one binary's exported surface. `path` may be a shared library, an
// executable, a relocatable object or a static archive. Results are appended to
// `items`; an unreadable binary is reported through `error`.
SKL_AMC_API bool collect_binary_surface(const std::string &path, const SurfaceCoverageOptions &options,
    std::vector<SurfaceItem> &items, std::string &error);

// Compares the artifact's declared surface with the collected binary items.
SKL_AMC_API bool compare_surface(
    const ABIModule &module, const std::vector<SurfaceItem> &binary, SurfaceCoverage &report, std::string &error);

// Reads type layouts from a binary's debug info: DWARF `.debug_info` and, for
// PE/COFF images, the PDB selected by `options`. A binary without usable debug
// info is not an error: `layouts` stays empty and the caller reports the types
// as unverified instead of claiming compatibility.
SKL_AMC_API bool collect_binary_layouts(const std::string &path, const SurfaceCoverageOptions &options,
    std::vector<LayoutType> &layouts, std::string &error);

// Compares the artifact's record/alias/enum layouts with the collected debug
// definitions and fills the layout section of `report`.
SKL_AMC_API bool compare_layouts(
    const ABIModule &module, const std::vector<LayoutType> &observed, SurfaceCoverage &report, std::string &error);

SKL_AMC_API void surface_coverage_to_text(const SurfaceCoverage &report, std::string &output);
SKL_AMC_API void surface_coverage_to_json(const SurfaceCoverage &report, std::string &output);

}   // namespace skl::amc::query

#endif   // AMC_QUERY_COVERAGE_H

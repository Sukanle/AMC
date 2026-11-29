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
#ifndef AMC_ELF_H
#define AMC_ELF_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

#include "SKL/AMC/Export.h"

namespace skl::amc {

// Minimal, dependency-free reader for the custom sections that carry an ABIX
// Metadata Region inside a compiled binary. It supports the three container
// formats ABIX targets:
//
//   * ELF64  (little-endian, x86_64 / aarch64 Linux)
//   * Mach-O (64-bit, x86_64 / arm64 macOS)
//   * PE32 / PE32+ (Windows)
//
// The parsing itself lives in the capability layer under SKL/ABIX/Binary/; this
// header keeps the historical AMC entry points as a thin compatibility shim.

struct BinarySection {
    std::string name;      // native section name (e.g. ".abix.metadata")
    std::string segment;   // Mach-O segment name ("__DATA"); empty for ELF
    uint32_t type = 0;
    uint64_t flags = 0;
    uint64_t address = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
};

// Historical name — the reader used to be ELF-only. Kept so existing callers
// keep compiling.
using ElfSection = BinarySection;

enum class BinaryFormat {
    UNKNOWN,
    ELF,
    MACHO,
    PE,
};

SKL_AMC_API BinaryFormat detect_binary_format(const uint8_t *data, size_t size) noexcept;

SKL_AMC_API bool is_elf(const uint8_t *data, size_t size) noexcept;
SKL_AMC_API bool is_macho(const uint8_t *data, size_t size) noexcept;
SKL_AMC_API bool is_pe(const uint8_t *data, size_t size) noexcept;

// True for any container format this reader understands (ELF, Mach-O or PE).
SKL_AMC_API bool is_binary(const uint8_t *data, size_t size) noexcept;

// Native section listing for the detected format. Dispatches to
// `read_elf_sections` / `read_macho_sections`.
SKL_AMC_API bool read_binary_sections(
    const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error);

SKL_AMC_API bool read_elf_sections(
    const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error);
SKL_AMC_API bool read_macho_sections(
    const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error);
SKL_AMC_API bool read_pe_sections(
    const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error);

// Translates a canonical ABIX section name in the ELF spelling (".abix.metadata")
// to the native spelling of `format`. Mach-O section names are limited to 16
// bytes and use "__abix_metadata" in the "__DATA" segment; PE section names are
// 8 bytes and use ".abix" / ".abix.n". Unknown names are returned unchanged.
SKL_AMC_API std::string native_section_name(BinaryFormat format, std::string_view canonical);

// Copies the bytes of the named section into `content`. `name` is given in the
// canonical ELF spelling and translated for the detected container. Returns
// false with a descriptive `error` for an unsupported/malformed image or a
// missing section.
SKL_AMC_API bool find_binary_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error);

// Container-specific lookups. `name` is the native section name (".abix.metadata"
// for ELF, "__abix_metadata" for Mach-O); use `native_section_name` to
// translate a canonical name first.
SKL_AMC_API bool find_elf_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error);
SKL_AMC_API bool find_macho_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error);
SKL_AMC_API bool find_pe_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error);

}   // namespace skl::amc

#endif

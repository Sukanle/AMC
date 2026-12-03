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

#include <cstdint>
#include <string>

#include <llvm/ADT/StringRef.h>
#include <llvm/TargetParser/Triple.h>

namespace skl::amc::lang {

// ABIX wire encodings that have no LLVM equivalent. ARCH/OS intentionally use
// llvm::Triple enums instead of duplicating LLVM's target tables.
enum class TargetAbi : uint32_t {
    Unspecified = 0,
};

enum class Endianness : uint32_t {
    Unknown = 0,
    Little = 1,
    Big = 2,
};

enum class PointerBits : uint32_t {
    Unspecified = 0,
    Bits64 = 64,
};

enum class CLongBits : uint32_t {
    Unspecified = 0,
    Bits32 = 32,
    Bits64 = 64,
};

// The single target declaration for an import. `triple` is the authoritative
// source; "host" resolves to the toolchain default. The two width fields are
// optional assertions for data-model edge cases, not a second source of truth.
struct TargetSpec {
    std::string triple;
    PointerBits pointer_bits = PointerBits::Unspecified;
    CLongBits c_long_bits = CLongBits::Unspecified;
};

// Concrete facts derived from a target triple. These are what the ABI module and
// the language frontends consume; they are never read back from user config.
struct TargetFacts {
    llvm::Triple::ArchType arch = llvm::Triple::UnknownArch;
    llvm::Triple::OSType os = llvm::Triple::UnknownOS;
    TargetAbi target_abi = TargetAbi::Unspecified;
    PointerBits pointer_bits = PointerBits::Unspecified;
    Endianness endianness = Endianness::Unknown;
    CLongBits c_long_bits = CLongBits::Unspecified;
};

// Convert ABIX/LLVM target facts to the stable numeric encodings written into
// `.abix` and the metadata region. Return false for a fact AMC cannot encode.
bool abix_arch(llvm::Triple::ArchType arch, uint32_t &value);
bool abix_os(llvm::Triple::OSType os, uint32_t &value);

// Normalize `spec.triple` (including "host"), derive `facts`, and validate the
// optional assertions. On success `spec.triple` is the canonical triple.
bool resolve_target_spec(TargetSpec &spec, TargetFacts &facts, std::string &error);

// Derive facts from a concrete LLVM triple without applying assertions.
bool target_facts_from_triple(llvm::StringRef triple, TargetFacts &facts, std::string &error);

// The rustc spelling of the host target. LLVM names the MinGW environment
// `x86_64-w64-windows-gnu` while rustc calls it `x86_64-pc-windows-gnu`, so a
// Rust import without an explicit triple must not forward the LLVM spelling.
std::string default_rust_triple();

}   // namespace skl::amc::lang

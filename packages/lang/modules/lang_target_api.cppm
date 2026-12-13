// Interface partition `target_api` of skl.amc.lang.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <cstdint>
#include <llvm/ADT/StringRef.h>
#include <llvm/TargetParser/Triple.h>
#include <string>

export module skl.amc.lang:target_api;

import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::lang {

// ABIX wire encodings that have no LLVM equivalent. ARCH/OS intentionally use
// llvm::Triple enums instead of duplicating LLVM's target tables.
enum class TargetArch : uint32_t {
    Unspecified = 0,
    X86_64 = 1,
    AArch64 = 2,
    RiscV64 = 3,
};

enum class TargetOs : uint32_t {
    Unspecified = 0,
    Linux = 1,
    MacOS = 2,
    Windows = 3,
};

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
    TargetArch arch = TargetArch::Unspecified;
    TargetOs os = TargetOs::Unspecified;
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
bool target_facts_from_triple(std::string_view triple, TargetFacts &facts, std::string &error);

// The rustc spelling of the host target. LLVM names the MinGW environment
// `x86_64-w64-windows-gnu` while rustc calls it `x86_64-pc-windows-gnu`, so a
// Rust import without an explicit triple must not forward the LLVM spelling.
std::string default_rust_triple();

}   // namespace skl::amc::lang

// Interface partition `rust_rust_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <cstdint>
#include <string>

export module skl.amc.backend:rust_rust_api;

import skl.amc.core;
import skl.amc.lang;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::lang::rust {

// ABIX IR -> Rust projection (`repr(C)` types + metadata region).
int run_backend(const char *input, const char *output);

// Map a packed ABIX primitive descriptor (see `amc::primitive_abi`) to the
// Rust type that preserves the C ABI on the target. Exposed for tests.
std::string primitive_rust_type(uint32_t primitive_abi);

// Preserve pointer-sized source spellings (`isize`, `usize`) and the C
// `c_long` / `c_ulong` aliases when projecting an ABIX primitive. Other
// primitives keep the ABI-width mapping above.
std::string primitive_rust_type(const amc::Type &type);

// Render the Rust projection for a module. Exposed for tests.
std::string generate_projection(const amc::ABIModule &module, const amc::ir::LoweringResult *lowering = nullptr);

}   // namespace skl::amc::lang::rust

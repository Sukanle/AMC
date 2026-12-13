// Interface partition `zig_zig_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <cstdint>
#include <string>

export module skl.amc.backend:zig_zig_api;

import skl.amc.core;
import skl.amc.lang;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::lang::zig {

// ABIX IR -> Zig projection (`extern` types/functions, owner RAII, metadata region).
int run_backend(const char *input, const char *output);

// Map a packed ABIX primitive descriptor (see `amc::primitive_abi`) to the Zig
// type that preserves the C ABI on the target. Exposed for tests.
std::string primitive_zig_type(uint32_t primitive_abi);

// Render the Zig projection for a module. Exposed for tests.
std::string generate_projection(const amc::ABIModule &module, const amc::ir::LoweringResult *lowering = nullptr);

}   // namespace skl::amc::lang::zig

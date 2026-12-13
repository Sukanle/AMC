// Interface partition `rust_rust_api` of skl.amc.frontend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.frontend:rust_rust_api;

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

// Rust source + `.abic.toml` -> ABIX IR.
int run_frontend(const char *config_path, const char *output_path);

}   // namespace skl::amc::lang::rust

// Interface partition `wasmcontext_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.compilation:wasmcontext_api;
import std.compat;

import skl.amc.core;
import skl.amc.backend;
import skl.amc.pass;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::compilation {

// WASM-safe subset facts for `amc context`. The context command is a Query
// consumer; the classifier lives in Backend, so Compilation is the bridge that
// is allowed to depend on Backend.
Json wasm_context_json(const ABIModule &module, bool include_names);
std::string wasm_context_llm(const ABIModule &module, bool include_names);

}   // namespace skl::amc::compilation

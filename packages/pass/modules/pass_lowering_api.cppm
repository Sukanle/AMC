// Interface partition `lowering_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass:lowering_api;

import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::pass {

struct LoweringOptions {
    bool strict = false;   // report rejected entities as errors instead of warnings
};

// M4: link semantic entities to their ABI counterparts. The pass does not
// rewrite the ABI module: it produces an explicit LoweringResult that backends
// and tools can consume without re-interpreting source semantics.
bool lower(const ir::Module &module, ir::LoweringResult &result, diagnostics::DiagnosticList &diagnostics,
    const LoweringOptions &options = {});

// Pipeline entry: write the lowering result back into the IR module. Lowering
// errors stay warnings by default so an artifact can still carry partial
// contracts; strict callers use `lower(..., LoweringOptions{true})`.
bool lower_pass(ir::Module &module, diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::pass

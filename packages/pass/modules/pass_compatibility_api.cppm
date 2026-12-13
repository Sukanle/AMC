// Interface partition `compatibility_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass:compatibility_api;

export import :pass_api;
import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::pass {

// frozen-contract / implementation compatibility. The comparison policy is
// named by IR/Compatibility; the pass turns its result into the shared
// diagnostic channel so CLI, Compilation and future tooling use the same path.
bool compare_modules(const ABIModule &contract, const ABIModule &implementation, ir::CompatibilityResult &result,
    Context &context, diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::pass

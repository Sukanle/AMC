// Interface partition `typemapping_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass:typemapping_api;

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

// A3: type-mapping compatibility report. The matching policy remains in
// Core/Adapter; the pass owns the error/diagnostic boundary used by CLI and
// Compilation.
bool build_compatibility_report(const ABIModule &source, const ABIModule &target, ABIModule &report, Context &context,
    diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::pass

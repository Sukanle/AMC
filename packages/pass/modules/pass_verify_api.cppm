// Interface partition `verify_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass:verify_api;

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

// A3: ABI validation is a pass, not a frontend/backend responsibility.
bool verify_abi(ir::Module &module, Context &context, diagnostics::DiagnosticList &diagnostics);

// A3: lowering references must resolve against the ABI view. This is the same
// consistency rule the backends apply, moved ahead of projection/emission.
bool verify_lowering(ir::Module &module, Context &context, diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::pass

// Interface partition `semantic_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass:semantic_api;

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

// A3: semantic validation is a pass. It checks that record/function/ownership
// references resolve inside the semantic model before lowering attaches them to
// ABI entities.
bool verify_semantic(ir::Module &module, Context &context, diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::pass

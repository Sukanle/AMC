// Interface partition `artifact_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass:artifact_api;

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

// A2/A3: artifact-level consistency checks that are independent of the ABI
// view: IR schema version and sidecar metadata.
bool verify_artifact(ir::Module &module, Context &context, diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::pass

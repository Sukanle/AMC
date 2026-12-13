// Interface partition `pipeline_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass:pipeline_api;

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

struct PipelineOptions {
    bool verify_artifact = true;
    bool verify_semantic = true;
    bool verify_abi = true;
    bool lowering = true;
    bool verify_lowering = true;
    bool strict = true;
};

// A3 standard pipeline: validate the semantic and ABI views, run lowering, then
// verify the resulting lowering references.
Pipeline make_default_pipeline();
Pipeline make_pipeline(const PipelineOptions &options);

bool run_default_pipeline(
    ir::Module &module, diagnostics::DiagnosticList &diagnostics, const PipelineOptions &options = {});

}   // namespace skl::amc::pass

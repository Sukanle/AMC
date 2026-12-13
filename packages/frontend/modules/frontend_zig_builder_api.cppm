// Interface partition `zig_builder_api` of skl.amc.frontend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <string>
#include <vector>

export module skl.amc.frontend:zig_builder_api;

export import :zig_zig_api;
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

// Z3: turn the parsed Zig declarations and the Z2 layout into the language-
// neutral ABI module. Functions are C ABI entries; types and pointees are
// resolved into stable TypeIDs so the existing backends and lowering passes
// can consume the artifact.
struct ZigBuildResult {
    amc::ABIModule module;
    std::vector<ParseError> errors;

    bool ok() const { return errors.empty(); }
};

ZigBuildResult build_module(const SourceModule &source, const ZigLayoutResult &layout, const ZigTargetFacts &target,
    const std::string &package_name = "zig", const std::string &package_version = "1.0",
    const std::vector<ZigExposedFunction> &exposed = {});

}   // namespace skl::amc::lang::zig

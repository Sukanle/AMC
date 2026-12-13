// Interface partition `compilation_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>
#include <vector>

export module skl.amc.compilation:compilation_api;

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

// A0 contract: CLI, MCP, LSP and SDK call this API instead of implementing
// their own configure/frontend/pass/backend sequence.
struct Request {
    std::filesystem::path config_path;
    std::filesystem::path build_directory;
    bool use_cache = true;
};

struct Result {
    ir::Module module;
    std::vector<backend::Artifact> artifacts;
    diagnostics::DiagnosticList diagnostics;

    [[nodiscard]] bool ok() const { return !diagnostics::has_errors(diagnostics); }
};

class Compiler {
public:
    virtual ~Compiler() = default;
    virtual Result compile(const Request &request) = 0;
};

}   // namespace skl::amc::compilation

// Interface partition `frontend_api` of skl.amc.frontend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

export module skl.amc.frontend:frontend_api;

import skl.amc.core;
import skl.amc.lang;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::frontend {

// A0 contract: a frontend turns source-language input into IR. It must not
// depend on any backend, and it must report unsupported constructs through
// diagnostics instead of silently lowering them.
struct Request {
    std::string language;
    std::filesystem::path config_path;
    std::filesystem::path source_root;
    std::vector<std::filesystem::path> files;
    std::vector<std::string> arguments;
};

struct Result {
    ir::Module module;
    diagnostics::DiagnosticList diagnostics;
    std::vector<std::filesystem::path> dependencies;

    [[nodiscard]] bool ok() const { return !diagnostics::has_errors(diagnostics); }
};

struct Frontend {
    std::string language;
    std::function<Result(const Request &)> run;
};

}   // namespace skl::amc::frontend

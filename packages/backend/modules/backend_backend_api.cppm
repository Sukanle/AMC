// Interface partition `backend_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

export module skl.amc.backend:backend_api;

import skl.amc.core;
import skl.amc.lang;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::backend {

// A0 contract: a backend reads a validated IR and emits files. It must not
// parse source languages or include Clang AST headers.
struct Artifact {
    std::string name;
    std::filesystem::path path;
    std::vector<uint8_t> bytes;
};

struct Request {
    const ir::Module *module = nullptr;
    std::string language;
    std::filesystem::path output_directory;
};

struct Result {
    std::vector<Artifact> artifacts;
    diagnostics::DiagnosticList diagnostics;

    [[nodiscard]] bool ok() const { return !diagnostics::has_errors(diagnostics); }
};

struct Backend {
    std::string language;
    std::function<Result(const Request &)> generate;
};

}   // namespace skl::amc::backend

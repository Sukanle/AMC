// Interface partition `frontend_api` of skl.amc.frontend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.frontend:frontend_api;
import std.compat;

import skl.amc.core;
import skl.amc.lang;
import skl.amc.impl;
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

// One configuration entry supplied by a source attribute (C++ or Rust).
// Provenance is emitted as `[[source_origin]]` in the `.attrs.toml` sidecar
// so the compilation stage records whether each effective entry came from
// source or `.abic.toml`.
struct SourceOrigin {
    std::string table;
    std::string identity;
    std::string attribute;
    std::string value;
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
};

// Validate the parsed source attributes and write `<output_path>.attrs.toml`
// for the compilation stage. Returns true when there is nothing to write.
bool write_source_attribute_sidecar(const std::string &output_path,
    const std::vector<skl::amc::lang::frontend::cpp::SourceAttribute> &attributes,
    const std::vector<SourceOrigin> &frontend_origins, std::string &error);

// Provenance-only overload for frontends whose markers are selection/provenance
// records without contract attributes (for example Zig comment annotations).
bool write_source_origin_sidecar(
    const std::string &output_path, const std::vector<SourceOrigin> &frontend_origins, std::string &error);

}   // namespace skl::amc::frontend

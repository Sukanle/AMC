// Interface partition `build_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>
#include <string>

export module skl.amc.compilation:build_api;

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

// What `amc build` was asked to do. The CLI parses the words; the compilation
// pipeline lives here and never reads `argv`.
struct BuildOptions {
    std::string config;       // -c <file>.abic.toml
    std::string positional;   // [file.abic.toml]
    std::string build_dir;    // -B <dir>
    std::string cache_dir;    // --cache <dir>
    std::string deps;         // --deps <comma-separated files>
};

int build_command(const std::filesystem::path &provider, const BuildOptions &options);

}   // namespace skl::amc::compilation

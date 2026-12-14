// Interface partition `cli_api` of skl.amc.cli.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>
#include <stdint.h>
#include <string>
#include <vector>

export module skl.amc.cli:cli_api;

export import :support_api;
import skl.amc.core;
import skl.amc.compilation;
import skl.amc.query;
import skl.amc.pass;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

namespace fs = std::filesystem;

export namespace skl::amc::cli {

// The unified error envelope is shared with the other AMC executables.
using amc::util::fail;
using amc::util::g_error_format;
using amc::util::g_error_format_invalid;
using amc::util::read_error_category;
using amc::util::usage_error;

// Top-level commands and aliases. The command-to-spelling table lives in
// `SKL/AMC/CLI/Reflect.h`; the command tree itself is built in `run()`.
using support::Command;


// Parse the argument vector and execute the selected command.
// `executable_dir` is where the language providers live.
int run(int argc, char **argv, const fs::path &executable_dir);


}   // namespace skl::amc::cli

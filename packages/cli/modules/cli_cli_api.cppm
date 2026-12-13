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
// `SKL/AMC/CLI/Reflect.h`; each command registers its handler with
// `support::register_command_handler` next to its implementation.
using support::Command;
using support::command_handler;
using support::CommandHandler;
using support::register_command_handler;


// Parse the argument vector and execute the selected command.
// `executable_dir` is where the language providers live.
int run(int argc, char **argv, const fs::path &executable_dir);

int cmd_context();
int cmd_metadata();
int cmd_adapter();
int cmd_query();
int cmd_symbols(bool publish);
int cmd_verify(const fs::path &provider);
int cmd_target();
int cmd_diff(bool compatibility);
int cmd_cache();
int cmd_generate(bool backend, const fs::path &provider);
int cmd_frontend(const fs::path &provider);
int cmd_inspect(bool validate);

}   // namespace skl::amc::cli

// Interface partition `config_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>
#include <string>
#include <toml++/toml.h>
#include <vector>

export module skl.amc.compilation:config_api;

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

// One `[[export]]` entry: output artifact and the optional symbol subset.
struct ExportSpec {
    std::filesystem::path output;
    std::vector<std::string> symbols;
};

// A4: configuration parsing shared by build/verify/generate. It is the first
// piece of the Compilation module; call sites should use this API rather than
// the CLI umbrella header.
bool parse_exports(const toml::table &table, std::vector<ExportSpec> &exports, std::string &error);

}   // namespace skl::amc::compilation

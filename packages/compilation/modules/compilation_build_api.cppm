// Interface partition `build_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>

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

// `amc build` entry point. The CLI only parses/forwards arguments; the
// compilation pipeline lives here.
int build_command(const std::filesystem::path &provider);

}   // namespace skl::amc::compilation

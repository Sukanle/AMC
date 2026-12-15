// Interface partition `compatibility_api` of skl.amc.query.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.query:compatibility_api;
import std.compat;

import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::query {

// Query-layer compatibility facade. It deliberately depends on the IR policy,
// not on Pass, so `amc query --compatible` keeps the Query -> Pass boundary.
bool compare(
    const ABIModule &contract, const ABIModule &implementation, ir::CompatibilityResult &result, std::string &error);

}   // namespace skl::amc::query

// Interface partition `codein_api` of skl.amc.lang.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <string>
#include <string_view>

export module skl.amc.lang:codein_api;

import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::backend {

// Shared CodeIn asset loader for language backends (C++, Rust, Zig).
//
// The build-tree path from Config.h is tried first; installed providers fall
// back to the install-relative data directory and to a CodeIn directory next to
// the executable. Results are cached for the life of the process.
bool read_codein_text(std::string_view relative, std::string &text, std::string &error);

// Convenience overload for callers that already treat a missing asset as a
// fatal backend error. Throws std::runtime_error.
std::string read_codein_text(std::string_view relative);

}   // namespace skl::amc::backend

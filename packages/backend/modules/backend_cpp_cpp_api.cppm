// Interface partition `cpp_cpp_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.backend:cpp_cpp_api;

import skl.amc.core;
import skl.amc.lang;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::lang::cpp {

// C++ projection generator: consumes an ABIX IR artifact and emits the C++
// header with compile-time layout checks.
int run_backend(const char *input, const char *output);

}   // namespace skl::amc::lang::cpp

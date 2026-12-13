// Interface partition `cpp_cpp_api` of skl.amc.frontend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <string>
#include <vector>

export module skl.amc.frontend:cpp_cpp_api;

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

// The clang resource directory (the installation prefix's resource folder),
// detected at build time via `clang -print-resource-dir` and injected as a
// compile definition.
extern const char * const kClangResourceDir;

// The resource directory to use at run time: $AMC_CLANG_RESOURCE_DIR when it is
// set and non-empty, else kClangResourceDir. A prebuilt binary bakes the
// builder's path, so a package has to be able to point at the LLVM the machine
// actually loads.
std::string clang_resource_dir();

int run_frontend(const char *config_path, const char *output_path);

// Empty when the build-time clang resource directory belongs to the clang this
// provider links against. A major mismatch is fatal: the built-in headers would
// come from another LLVM than the one providing the AST API. A minor mismatch
// is reported on stderr and is not fatal.
std::string clang_resource_dir_problem();

void append_macos_sysroot(std::vector<std::string> &flags);

// Non-Apple targets: point the clang we are linked against at the resource
// directory detected at build time, so the built-in headers (stddef.h,
// stdarg.h, ...) are found without an .abic.toml naming a toolchain version.
void append_clang_resource_dir(std::vector<std::string> &flags);

}   // namespace skl::amc::lang::cpp

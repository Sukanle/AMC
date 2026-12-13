/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#pragma once


#include <string>
#include <vector>

namespace skl::amc::lang::cpp {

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

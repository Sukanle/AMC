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
#ifndef SKL_AMC_VERSION_H
#define SKL_AMC_VERSION_H

// AMC version system.
//
// AMC uses ABIX's packed numeric version (`SKL/ABIX/Util/Version.h`): every
// version is one unsigned integer,
//
//   major * 10'000'000 + minor * 100'000 + patch
//
// so a version orders correctly as a number and still unpacks into a triple.
// The three macros below are the single source of truth: CMake reads them (see
// CMakeLists.txt) to set `project(AMC VERSION ...)` and the installed package
// version, so the CLI string, the providers' reported version and the headers
// cannot drift.
#include "SKL/ABIX/Util/Version.h"
#include "SKL/AMC/Export.h"

#define SKL_AMC_VERSION_MAJOR 0
#define SKL_AMC_VERSION_MINOR 5
#define SKL_AMC_VERSION_PATCH 0

#define SKL_AMC_VERSION_NUMBER(major, minor, patch) SKL_ABIX_VERSION_NUMBER(major, minor, patch)

#define SKL_AMC_VERSION SKL_AMC_VERSION_NUMBER(SKL_AMC_VERSION_MAJOR, SKL_AMC_VERSION_MINOR, SKL_AMC_VERSION_PATCH)

#define SKL_AMC_VERSION_STRING                \
    SKL_ABIX_STRINGIFY(SKL_AMC_VERSION_MAJOR) \
    "." SKL_ABIX_STRINGIFY(SKL_AMC_VERSION_MINOR) "." SKL_ABIX_STRINGIFY(SKL_AMC_VERSION_PATCH)

// C++ ABI identity of the artifact layer: the minor series of the AMC version
// with the patch digit fixed at 0, so 0.4.0 and 0.4.4 share one value while
// 0.5.0 moves it. See docs/architecture/cpp-abi-policy.md.
#define SKL_AMC_ABI_VERSION SKL_AMC_VERSION_NUMBER(SKL_AMC_VERSION_MAJOR, SKL_AMC_VERSION_MINOR, 0)

#ifdef __cplusplus
namespace skl::amc {

// `"0.4.0"` — the version the library was compiled with. Providers report it
// in their manifest and `amc --version` prints it.
SKL_AMC_API const char *skl_amc_version_string() noexcept;

// `SKL_AMC_VERSION` as a number, for consumers that compare rather than print.
SKL_AMC_API unsigned skl_amc_version_number() noexcept;

// ABI identity check for embedders that ship their own copy of the headers.
// A shared library reports the value it was compiled with; a consumer that
// sees a different `SKL_AMC_ABI_VERSION` must not cross the boundary.
SKL_AMC_API int skl_amc_abi_version() noexcept;

}   // namespace skl::amc
#endif   // __cplusplus

#endif   // SKL_AMC_VERSION_H

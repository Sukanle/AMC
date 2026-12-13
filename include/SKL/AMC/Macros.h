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
#include "SKL/AMC/Macros.h"

// Version macros only. A module unit may include this in its global module
// fragment: the macros do not cross a module boundary, and this header declares
// nothing for the importer to conflict with. `Version.h` includes it and adds
// the declarations.
#include "SKL/ABIX/Macros.h"

#define SKL_AMC_VERSION_MAJOR 0
#define SKL_AMC_VERSION_MINOR 5
#define SKL_AMC_VERSION_PATCH 2

#define SKL_AMC_VERSION_NUMBER(major, minor, patch) SKL_ABIX_VERSION_NUMBER(major, minor, patch)

// The inverse of SKL_ABIX_VERSION_NUMBER. ABIX moved its macro surface to
// SKL/ABIX/Macros.h and dropped this one; AMC still uses it.
#define SKL_ABIX_VERSION_EXTRACT(version, major, minor, patch) \
    major = ((version) / 10'000'000U);                         \
    minor = (((version) / 100'000U) % 100U);                   \
    patch = ((version) % 100'000U)

#define SKL_AMC_VERSION SKL_AMC_VERSION_NUMBER(SKL_AMC_VERSION_MAJOR, SKL_AMC_VERSION_MINOR, SKL_AMC_VERSION_PATCH)

#define SKL_AMC_VERSION_STRING                \
    SKL_ABIX_STRINGIFY(SKL_AMC_VERSION_MAJOR) \
    "." SKL_ABIX_STRINGIFY(SKL_AMC_VERSION_MINOR) "." SKL_ABIX_STRINGIFY(SKL_AMC_VERSION_PATCH)

// C++ ABI identity of the artifact layer: the minor series of the AMC version
// with the patch digit fixed at 0, so 0.4.0 and 0.4.4 share one value while
// 0.5.0 moves it. See docs/architecture/cpp-abi-policy.md.
#define SKL_AMC_ABI_VERSION SKL_AMC_VERSION_NUMBER(SKL_AMC_VERSION_MAJOR, SKL_AMC_VERSION_MINOR, 0)

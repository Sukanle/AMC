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
#ifndef SKL_AMC_EXPORT_H
#define SKL_AMC_EXPORT_H

// Export/visibility contract for the AMC artifact layer
// (`abix-format`, `abix-abi`, `abix-metadata`, `abix-tools`, `amc-platform`,
// `amc-io`).
//
// The default build produces static archives and defines no `SKL_AMC_SHARED`
// macro: `SKL_AMC_API` expands to nothing and the headers stay usable from a
// bare `-Iinclude` link, which is what provider modules, generated consumers
// and the interop fixtures rely on.
//
// `-DAMC_ARTIFACT_SHARED=ON` builds versioned shared libraries instead. That
// build compiles with `-fvisibility=hidden`, so every declaration a consumer
// may call must carry `SKL_AMC_API`. `SKL_AMC_SHARED` is propagated to
// consumers through the exported CMake targets; `SKL_AMC_EXPORTS` is defined
// only while compiling the library itself.
//
// ABI policy: see docs/architecture/cpp-abi-policy.md. The version and ABI
// identity live in `SKL/AMC/Version.h`; `SKL_AMC_ABI_VERSION` is derived from
// the AMC minor series and reported by `skl_amc_abi_version()`.

#if defined(_WIN32) || defined(__CYGWIN__)
#  if !defined(SKL_AMC_SHARED)
#    define SKL_AMC_API
#  elif defined(SKL_AMC_EXPORTS)
#    define SKL_AMC_API __declspec(dllexport)
#  else
#    define SKL_AMC_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define SKL_AMC_API __attribute__((visibility("default")))
#else
#  define SKL_AMC_API
#endif

// The artifact layer's version and ABI identity live in `SKL/AMC/Version.h`,
// which builds on this export contract.

#endif   // SKL_AMC_EXPORT_H

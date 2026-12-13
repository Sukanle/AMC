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
#ifndef AMC_CORE_GENERATED_H
#define AMC_CORE_GENERATED_H

// Warning banner emitted at the top of every AMC-generated file (similar to
// Qt's MOC). It lives in Core rather than in a single language backend so that
// every generator — the language backends (`AMC/src/Lang/*`) and the Core
// generators (`Adapter.cpp`, `Lua.cpp`) — shares one wording and one place to
// change it.
//
// Design principle: the shared macro only answers "what is this file, why must
// I not edit it, and where should I change instead". Generator identity, ABI
// target information, and file-purpose explanations belong in file-specific
// comments that follow this banner, not in the macro itself.
//
// The comment marker is a macro parameter rather than a hard-coded `//`, so
// every generator spells its own output language's comment syntax:
//
//   AMC_GENERATED_FILE_WARNING("//")   // C++ / Rust / Zig
//   AMC_GENERATED_FILE_WARNING("--")   // Lua
//
// Expanding to a run of adjacent string literals means it can be concatenated
// (or streamed) directly into a larger emission call. The trailing marker line
// separates the banner from the file-specific comments that follow.
#include "SKL/AMC/Core/GeneratedMacros.h"

#endif   // AMC_CORE_GENERATED_H

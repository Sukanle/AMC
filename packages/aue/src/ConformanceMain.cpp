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
// abix-conformance: the command line around `skl::aue::run_conformance`.

// Include the C library header before the extern "C" block: on libc++
// (macOS) its declarations already enter the global module through the std
// module, and including <stdio.h> inside extern "C" conflicts on __sputc.
#include <stdio.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include <print>
#include <string>

import skl.aue;

int main(int argc, char **argv) {
    const char *script = nullptr;
    auto requested = skl::aue::compiled_level;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--requested" && i + 1 < argc) {
            const std::string value = argv[++i];
            if (value == "l0")
                requested = skl::aue::Level::L0;
            else if (value == "l1")
                requested = skl::aue::Level::L1;
            else if (value == "l2")
                requested = skl::aue::Level::L2;
            else {
                std::print(stderr, "abix-conformance: unknown level '{}'\n", value);
                return 2;
            }
        } else if (script == nullptr) {
            script = argv[i];
        } else {
            std::print(stderr, "usage: abix-conformance <script.lua> [--requested l0|l1|l2]\n");
            return 2;
        }
    }
    if (script == nullptr) {
        std::print(stderr, "usage: abix-conformance <script.lua> [--requested l0|l1|l2]\n");
        return 2;
    }
    return skl::aue::run_conformance(script, requested);
}

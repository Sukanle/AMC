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
// The Aue conformance runner as an mtest case: the same script under L0 and L1
// must produce byte-identical observable output, and requesting L2 on an L1
// build must degrade rather than upgrade.
#include "Aue/Aue.h"

import mcpplibs.mtest;

#include <filesystem>
#include <print>
#include <string>

using mcpplibs::mtest::fail;

namespace {

void check(bool condition, const char *message) {
    if (!condition) fail(message);
}

// `mcpp test` runs the program from `bin/<pkg>/`, so the package directory is
// found by walking up to the checkout root. A run directory deeper in the tree
// resolves the same way.
std::string script(const char *name) {
    std::error_code ec;
    auto dir = std::filesystem::current_path(ec);
    for (int level = 0; level < 8 && !dir.empty(); ++level) {
        const auto candidate = dir / "packages" / "aue" / name;
        if (std::filesystem::exists(candidate, ec)) return candidate.string();
        dir = dir.parent_path();
    }
    return name;   // the working directory holds it
}

}   // namespace

mcpplibs::mtest::UTest aue_test{
    "aue_test", [] {
        check(skl::aue::run_conformance(script("Conformance.lua").c_str(), skl::aue::Level::L1) == 0,
            "Conformance.lua: L0 and L1 agree");
        check(skl::aue::run_conformance(script("Edges.lua").c_str(), skl::aue::Level::L1) == 0,
            "Edges.lua: L0 and L1 agree");
        check(skl::aue::run_conformance(script("Conformance.lua").c_str(), skl::aue::Level::L2) == 0,
            "requesting L2 degrades to the compiled level and still agrees");
        std::print("aue-test: all checks passed\n");
    }};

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

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Frontend/Zig/Zig.h"

#include <string>
#include <vector>

namespace skl::amc::lang::zig {

// Z3: turn the parsed Zig declarations and the Z2 layout into the language-
// neutral ABI module. Functions are C ABI entries; types and pointees are
// resolved into stable TypeIDs so the existing backends and lowering passes
// can consume the artifact.
struct ZigBuildResult {
    amc::ABIModule module;
    std::vector<ParseError> errors;

    bool ok() const { return errors.empty(); }
};

ZigBuildResult build_module(const SourceModule &source, const ZigLayoutResult &layout, const ZigTargetFacts &target,
    const std::string &package_name = "zig", const std::string &package_version = "1.0",
    const std::vector<ZigExposedFunction> &exposed = {});

}   // namespace skl::amc::lang::zig

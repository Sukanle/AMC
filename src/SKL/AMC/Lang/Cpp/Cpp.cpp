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
import skl.amc.frontend;

import skl.amc.backend;

import skl.amc.lang;

import skl.amc.core;

#include <string>
#include "SKL/AMC/Macros.h"

#include <format>
#include <print>

int main(int argc, char **argv) {
    if (const std::string problem = skl::amc::lang::cpp::clang_resource_dir_problem(); !problem.empty()) {
        std::print(stderr, "amc-cpp: clang resource directory check failed: {}\n", problem);
        return 2;
    }

    static const skl::amc::lang::Provider provider{
        "cpp",
        {
          {skl::amc::support::Capability::FRONTEND, skl::amc::lang::cpp::run_frontend},
          {skl::amc::support::Capability::BACKEND, skl::amc::lang::cpp::run_backend},
          },
        SKL_AMC_VERSION_STRING,
        {"templates", "interfaces"},
    };
    return skl::amc::lang::run_provider(argc, argv, provider);
}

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

#include "SKL/AMC/Macros.h"

import skl.amc.frontend;

import skl.amc.backend;

import skl.amc.lang;

import skl.amc.core;

int main(int argc, char **argv) {
    static const skl::amc::lang::Provider provider{
        "zig",
        {
          {skl::amc::support::Capability::FRONTEND, skl::amc::lang::zig::run_frontend},
          {skl::amc::support::Capability::BACKEND, skl::amc::lang::zig::run_backend},
          },
        SKL_AMC_VERSION_STRING,
        {                                                                    "target" },
    };
    return skl::amc::lang::run_provider(argc, argv, provider);
}

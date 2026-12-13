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
// Version-system gate: the packed numeric scheme, the header macros and the
// values reported by the artifact layer must all agree. Works in both the
// static and the shared build.
import mcpplibs.mtest;

using mcpplibs::mtest::fail;


import skl.amc.core;

#include "SKL/AMC/Macros.h"
#include "SKL/ABIX/Macros.h"
#include <format>
#include <print>

#include <cstring>
#include <string>

namespace {


void check(bool condition, const char *message) {
    if (!condition) fail(message);
}

}   // namespace

mcpplibs::mtest::UTest version_test{
    "version_test", [] {
        // Packing rule: major * 10'000'000 + minor * 100'000 + patch.
        check(SKL_ABIX_VERSION_NUMBER(0, 4, 0) == 400'000U, "0.4.0 packs to 400000");
        check(SKL_ABIX_VERSION_NUMBER(1, 2, 3) == 10'200'003U, "1.2.3 packs to 10200003");
        check(SKL_ABIX_VERSION_NUMBER(99, 99, 99'999) == 999'999'999U, "largest packed value fits in 32 bits");
        check(SKL_ABIX_VERSION_NUMBER(100, 200, 300'000) == SKL_ABIX_VERSION_NUMBER(0, 0, 0),
            "each field is reduced modulo its width");

        unsigned major = 0, minor = 0, patch = 0;
        SKL_ABIX_VERSION_EXTRACT(SKL_ABIX_VERSION_NUMBER(1, 2, 3), major, minor, patch);
        check(major == 1 && minor == 2 && patch == 3, "extract is the inverse of packing");

        // The project version and the container format version are independent
        // descendants of the same scheme.
        check(SKL_AMC_VERSION
                  == SKL_AMC_VERSION_NUMBER(SKL_AMC_VERSION_MAJOR, SKL_AMC_VERSION_MINOR, SKL_AMC_VERSION_PATCH),
            "SKL_AMC_VERSION is the packed triple");
        check(SKL_ABIX_FORMAT_VERSION == SKL_ABIX_VERSION_NUMBER(0, 4, 0), "the .abix container is 0.4.0");
        check(SKL_ABIX_PROJECT_VERSION
                  == SKL_ABIX_VERSION_NUMBER(SKL_ABIX_VERSION_MAJOR, SKL_ABIX_VERSION_MINOR, SKL_ABIX_VERSION_PATCH),
            "SKL_ABIX_PROJECT_VERSION is the packed triple");

        // The library must report what the headers declare.
        check(skl::amc::skl_amc_version_number() == SKL_AMC_VERSION, "runtime version number matches the header");
        check(std::strcmp(skl::amc::skl_amc_version_string(), SKL_AMC_VERSION_STRING) == 0,
            "runtime version string matches the header");
        check(static_cast<unsigned>(skl::amc::skl_amc_abi_version()) == SKL_AMC_ABI_VERSION,
            "runtime ABI version matches the header");

        // The ABI generation follows the minor series, not the patch digit.
        check(SKL_AMC_ABI_VERSION == SKL_AMC_VERSION_NUMBER(SKL_AMC_VERSION_MAJOR, SKL_AMC_VERSION_MINOR, 0),
            "the ABI generation fixes the patch digit at 0");

        std::print("amc-version-test: version {}, number {}, ABI {}, .abix format {}\n",
            skl::amc::skl_amc_version_string(), skl::amc::skl_amc_version_number(), skl::amc::skl_amc_abi_version(),
            static_cast<unsigned>(SKL_ABIX_FORMAT_VERSION));
    }};

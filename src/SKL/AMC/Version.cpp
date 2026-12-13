#include "SKL/AMC/Macros.h"
import skl.amc.core;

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

namespace skl::amc {

const char *skl_amc_version_string() noexcept { return SKL_AMC_VERSION_STRING; }

unsigned skl_amc_version_number() noexcept { return SKL_AMC_VERSION; }

int skl_amc_abi_version() noexcept { return static_cast<int>(SKL_AMC_ABI_VERSION); }

}   // namespace skl::amc

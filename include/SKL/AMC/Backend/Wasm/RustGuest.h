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

#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"

#include <string>

namespace skl::amc::lang::wasm {

struct RustGuestOptions {
    std::string crate_name = "amc_wasm_guest";
    std::string crate_version = "0.1.0";
};

struct RustGuestFiles {
    std::string lib_rs;       // guest/rust/amc_wasm.rs
    std::string cargo_toml;   // guest/rust/Cargo.toml
};

// Emit the wasm32 guest SDK: canonical encode/decode helpers, typed wrappers
// over the single `amc_wasm_call` import, EPCD `Result`, handle helpers and
// the `on_event` export. The crate is `std`-based (plan Q2) and builds with
// `--target wasm32-unknown-unknown`.
SKL_AMC_API bool generate_rust_guest(const ABIModule &module, const WasmContract &contract,
    const RustGuestOptions &options, RustGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

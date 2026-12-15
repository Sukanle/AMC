// Interface partition `wasm_rustguest_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.backend:wasm_rustguest_api;
import std.compat;

export import :wasm_contract_api;
import skl.amc.core;
import skl.amc.lang;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::lang::wasm {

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
bool generate_rust_guest(const ABIModule &module, const WasmContract &contract, const RustGuestOptions &options,
    RustGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

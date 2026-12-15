// Interface partition `wasm_typescriptguest_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.backend:wasm_typescriptguest_api;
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

struct TypeScriptGuestOptions {
    std::string module_name = "amc_wasm";
    std::string package_version = "0.1.0";
};

struct TypeScriptGuestFiles {
    std::string types;          // guest/typescript/amc_wasm.d.ts
    std::string runtime;        // guest/typescript/amc_wasm.js
    std::string package_json;   // guest/typescript/package.json
};

// Emit the TypeScript declaration file and the ESM JavaScript runtime helper.
// This is the typed AI/IDE and host-side JavaScript path; it does not claim a
// JavaScript guest runtime. The helper encodes/decodes the canonical values and
// delegates the actual call to a user-provided transport.
bool generate_typescript_guest(const ABIModule &module, const WasmContract &contract,
    const TypeScriptGuestOptions &options, TypeScriptGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

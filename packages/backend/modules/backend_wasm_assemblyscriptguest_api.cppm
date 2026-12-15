// Interface partition `wasm_assemblyscriptguest_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.backend:wasm_assemblyscriptguest_api;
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

struct AssemblyScriptGuestOptions {
    std::string module_name = "amc_wasm";
    std::string package_version = "0.1.0";
};

struct AssemblyScriptGuestFiles {
    std::string source;         // guest/assemblyscript/amc_wasm.ts
    std::string asconfig;       // guest/assemblyscript/asconfig.json
    std::string package_json;   // guest/assemblyscript/package.json
};

// Emit the AssemblyScript guest SDK: canonical little-endian codec, typed
// wrappers over `amc_wasm_call`, EPCD results, record classes and the
// `on_event` export. AssemblyScript is the typed guest path; it is not a
// JavaScript runtime.
bool generate_assemblyscript_guest(const ABIModule &module, const WasmContract &contract,
    const AssemblyScriptGuestOptions &options, AssemblyScriptGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

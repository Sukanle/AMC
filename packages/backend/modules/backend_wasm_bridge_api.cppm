// Interface partition `wasm_bridge_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <string>
#include <vector>

export module skl.amc.backend:wasm_bridge_api;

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

struct BridgeOptions {
    // `user` keeps the bridge runtime-agnostic and emits the adapter contract
    // only; `wamr` additionally emits the reference WAMR adapter. AMC never
    // links or vendors a runtime.
    std::string runtime = "user";
    std::vector<std::string> capabilities;
};

struct BridgeFiles {
    std::string header;           // bridge/amc_wasm_bridge.h
    std::string source;           // bridge/amc_wasm_bridge.cpp
    std::string runtime_header;   // bridge/amc_wasm_runtime.h
    std::string runtime_readme;   // bridge/amc_wasm_runtime.md
    std::string wamr_adapter;     // bridge/amc_wasm_wamr.cpp (wamr only)
    std::string manifest;         // bridge/amc_wasm_manifest.json
};

// Emit the runtime-agnostic host bridge core: canonical region I/O, function
// dispatch, handle table with generation checks, capability gate and EPCD
// error mapping. The WAMR adapter is emitted separately and only compiles when
// `AMC_WASM_RUNTIME_WAMR` is defined.
bool generate_bridge(const ABIModule &module, const WasmContract &contract, const BridgeOptions &options,
    BridgeFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

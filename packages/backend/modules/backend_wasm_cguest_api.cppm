// Interface partition `wasm_cguest_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <cstdint>
#include <string>

export module skl.amc.backend:wasm_cguest_api;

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

struct CGuestOptions {
    // Prefix for the generated C symbols and the include guard.
    std::string prefix = "amc_wasm";
    // Static input/output region size. The guest SDK never allocates.
    uint32_t buffer_size = 64U * 1'024U;
};

struct CGuestFiles {
    std::string header;   // guest/c/amc_wasm.h
    std::string source;   // guest/c/amc_wasm.c
};

// Emit the wasm32 C guest SDK: canonical little-endian encode/decode helpers,
// typed wrappers over the single `amc_wasm_call` import, EPCD status, handle
// helpers and a weak `on_event` export. The SDK is freestanding: it includes
// only <stdint.h>, <stddef.h> and <stdbool.h> and uses caller-visible static
// buffers.
bool generate_c_guest(const ABIModule &module, const WasmContract &contract, const CGuestOptions &options,
    CGuestFiles &files, std::string &error);

}   // namespace skl::amc::lang::wasm

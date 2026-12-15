// Interface partition `wasm_classify_api` of skl.amc.backend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.backend:wasm_classify_api;
import std.compat;

export import :wasm_contract_api;
export import :wasm_canonical_api;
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

struct ClassifyOptions {
    uint32_t profile_version = kProfileVersion;
    uint32_t contract_version = kContractVersion;
    // Fail closed on any exported entity outside the WASM-safe subset. The
    // non-strict mode is diagnostic only: unsafe entities are skipped with a
    // warning and the safe subset still produces a contract.
    bool strict = true;
    // `nested-records` feature: allow nested POD records, fixed arrays and
    // abix_optional<T> fields. Pointers and dynamic views stay rejected.
    bool nested_records = false;
};

// Filter an ABIX module down to the WASM-safe contract. The exported surface is
// `module.symbols` (falling back to all free functions when the artifact has no
// symbol table), plus every declared interface.
//
// Returns false only when the diagnostic list contains errors. The contract
// body is still filled in non-strict mode with the safe subset.
bool classify_wasm_contract(const ABIModule &module, const ClassifyOptions &options, WasmContract &contract,
    diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::lang::wasm

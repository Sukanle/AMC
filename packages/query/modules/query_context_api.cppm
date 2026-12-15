// Interface partition `context_api` of skl.amc.query.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.query:context_api;
import std.compat;

import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc {

// AI-P1: render an ABI module as an LLM-friendly context document.
//
// The `llm` format is a deterministic, token-efficient outline: types are
// indexed as T0..Tn, fields as F0..Fn and functions as P0..Pn so that every
// cross reference is a short index instead of a repeated 32-hex-digit hash.
// The authoritative hashes are still printed once on the owning record, so
// the document stays self-contained and precise.
//
// `include_names` mirrors `amc dump --no-names`: when false, semantic names
// are omitted (useful once `.abix.names` has been stripped) while indices and
// hashes keep the context fully resolvable.
std::string context_to_llm(const ABIModule &module, bool include_names);
std::string context_to_json(const ABIModule &module, bool include_names);

}   // namespace skl::amc

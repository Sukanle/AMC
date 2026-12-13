// Interface partition `codegen_api` of skl.amc.lang.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <cstdint>
#include <string>
#include <string_view>

export module skl.amc.lang:codegen_api;

import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::backend {

// Shared, language-neutral code generation helpers. Keeping these in one place
// stops the C++, Rust and Zig backends from drifting on identifier and literal
// spelling.

// Lowercase 0x-prefixed hexadecimal, without a suffix.
std::string hex_u64(uint64_t value);

// Lowercase 0x-prefixed hexadecimal with a C++ `ULL` suffix.
std::string hex_u64_ull(uint64_t value);

// Turn an ABI spelling into a C-family identifier: `::` collapses to a single
// `_` and every other non-alphanumeric character becomes `_`. Case is kept.
std::string sanitize_identifier(std::string_view name);

// Quote a value as a C-family string literal. Backslash, double quote, newline,
// carriage return and tab are escaped; everything else is copied verbatim.
std::string escape_string_literal(std::string_view value);

}   // namespace skl::amc::backend

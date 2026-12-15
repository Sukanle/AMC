// Interface partition `support_api` of skl.amc.cli.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.cli:support_api;
import std.compat;
import skl.amc.artifact;

import skl.amc.core;
import skl.amc.compilation;
import skl.amc.query;
import skl.amc.pass;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::cli {

// Shared CLI formatting/diagnostic helpers. Kept out of CLI.h so the command
// surface does not drag the IR into the interface layer.
std::string json_quote(const std::string &value);
bool parse_hash128(const std::string &text, amc::Hash128 &value);
std::string hash_key(amc::Hash128 value);
std::string elf_meta_document(const std::string &key, const amc::MetadataHeader &header);
std::string abi_diagnostics(const amc::ABIModule &reference, const amc::VerifyResult &result);
std::string abi_diagnostics_json(const amc::ABIModule &reference, const amc::VerifyResult &result);

}   // namespace skl::amc::cli

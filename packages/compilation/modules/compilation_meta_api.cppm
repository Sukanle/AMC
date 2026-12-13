// Interface partition `meta_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <filesystem>
#include <string>

export module skl.amc.compilation:meta_api;

import skl.amc.core;
import skl.amc.backend;
import skl.amc.pass;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::compilation {

// Emit the `.abix.meta` sidecar used by symbol servers and CI indexing.
bool write_abix_meta(const ABIModule &module, const std::filesystem::path &artifact, std::string &error);

// Read `<artifact>.meta` when it exists. `abi_hash` comes from `[package]`
// and `metadata_id` from `[metadata]`. Returns false with an empty `error`
// when the sidecar is absent, and false with `error` set when it is malformed.
bool read_abix_meta_identity(
    const std::filesystem::path &artifact, Hash128 &abi_hash, Hash128 &metadata_id, std::string &error);

}   // namespace skl::amc::compilation

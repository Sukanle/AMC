// Interface partition `meta_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.compilation:meta_api;
import std.compat;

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

// One effective build configuration entry and where it came from: a source
// attribute ("source") or the `.abic.toml` ("toml"). Recorded as
// `[[config_source]]` in `.abix.meta`; provenance is not ABI identity and never
// enters the `.abix` image.
struct ConfigOrigin {
    std::string table;
    std::string identity;
    std::string origin;      // "source" | "toml"
    std::string attribute;   // source attribute spelling, e.g. "abix(contract)"
    std::string value;       // optional value (e.g. [[abix(expose)]] name)
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
};

// Emit the `.abix.meta` sidecar used by symbol servers and CI indexing, with
// the effective configuration provenance appended as `[[config_source]]`.
bool write_abix_meta(const ABIModule &module, const std::filesystem::path &artifact,
    const std::vector<ConfigOrigin> &config_origins, std::string &error);

// One export entry in the generated bridge manifest.
struct GeneratedExportInfo {
    std::string output;            // [[expose]].output as written in the config
    std::string artifact;          // file name of the exported .abix copy under generated/abix/
    std::string metadata;          // metadata C source file name under generated/abix/
    std::string metadata_symbol;   // C symbol holding the Metadata Region bytes
};

// Write a C translation unit that embeds the ABIX Metadata Region of `module`
// in the `.abix.metadata` section (`.abix` on PE, `__DATA,__abix_metadata` on
// Mach-O). Compiling it with a C compiler produces the metadata table object;
// `amc metadata --from-elf` and loaders can then read the module from the
// compiled binary. The file defines a single external constant array `symbol`.
bool write_generated_metadata_source(
    const ABIModule &module, const std::filesystem::path &path, const std::string &symbol, std::string &error);

// Write `generated/abix/manifest.json`, the deterministic index of the standard
// bridge layout: package identity, language, bridge source path (relative to
// `source_base`, or null), and the exported `.abix`/`metadata.c` entries.
bool write_generated_bridge_manifest(const std::filesystem::path &source_base, const std::string &package,
    const std::string &version, const std::string &language, const std::string &bridge,
    const std::vector<GeneratedExportInfo> &exports, std::string &error);

// Read `<artifact>.meta` when it exists. `abi_hash` comes from `[package]`
// and `metadata_id` from `[metadata]`. Returns false with an empty `error`
// when the sidecar is absent, and false with `error` set when it is malformed.
bool read_abix_meta_identity(
    const std::filesystem::path &artifact, Hash128 &abi_hash, Hash128 &metadata_id, std::string &error);

}   // namespace skl::amc::compilation

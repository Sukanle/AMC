// Interface partition `provider_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

export module skl.amc.compilation:provider_api;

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

// One entry of `AMC/providers.toml`. `roles` contains `frontend` and/or
// `backend`; `protocol` is `jsonl-v1` for provider processes and `direct` for
// built-in backends such as the Aue/Lua contract writer.
struct ProviderManifestEntry {
    std::string language;
    std::string executable;
    std::vector<std::string> roles;
    std::string protocol;
    std::string contract;
    // Optional stability marker: "stable" (default when absent) or
    // "experimental". A backend-only projection that is still missing a
    // frontend or toolchain integration advertises this so `--describe-language`
    // does not read as a complete implementation.
    std::string maturity;
    std::vector<std::string> features;
};

struct ProviderManifest {
    uint32_t version = 1;
    std::vector<ProviderManifestEntry> providers;
};

bool load_provider_manifest(
    const std::filesystem::path &executable_dir, ProviderManifest &manifest, std::string &error);
const ProviderManifestEntry *find_provider_manifest(const ProviderManifest &manifest, const std::string &language);
std::string describe_provider(const ProviderManifestEntry &provider);

// Resolve the `amc-<language>` provider executable that sits next to `amc`.
// `base_provider` is the path to the reference `amc-cpp` provider computed by
// the driver; the C++ provider is returned unchanged for the default language.
std::filesystem::path provider_executable(const std::filesystem::path &base_provider, const std::string &language);

// Run a provider capability over the JSON-lines IPC protocol.
bool dispatch_provider(const std::filesystem::path &provider, support::Capability capability,
    const std::filesystem::path &input, const std::filesystem::path &output, std::string &error);

// Dispatch a provider `backend` capability, defaulting the output to
// `amc_generated<extension>` when `destination` does not already carry it.
int generate(const std::filesystem::path &provider, const std::filesystem::path &input,
    const std::filesystem::path &destination, const std::string &extension);

}   // namespace skl::amc::compilation

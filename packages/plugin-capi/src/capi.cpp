// AMOD-08: the C ABI a host uses before it calls ABIX's loader. The translated
// unit is C++ internally, but the boundary is C only: opaque handle, versioned
// options structs, borrowed views and no exception crossing.
module;
/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <string>
#include <vector>

#include "SKL/AMC/Plugin/CAPI.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>

#include <toml++/toml.h>

namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "SKL/AMC/Macros.h"

module skl.amc.plugin_capi;

import skl.amc.plugin;
import skl.amc.core;

namespace {

using skl::amc::ABIModule;
using skl::amc::Hash128;

std::array<uint8_t, 16> wire_bytes(Hash128 value) {
    std::array<uint8_t, 16> bytes{};
    for (int i = 0; i < 8; ++i) {
        bytes[static_cast<size_t>(i)] = static_cast<uint8_t>(value.lo >> (i * 8));
        bytes[static_cast<size_t>(i) + 8] = static_cast<uint8_t>(value.hi >> (i * 8));
    }
    return bytes;
}

bool parse_hash128(std::string_view text, Hash128 &hash) {
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text.remove_prefix(2);
    if (text.size() != 32) return false;
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    const auto parse16 = [&](std::string_view part, uint64_t &out) {
        out = 0;
        for (const char c : part) {
            const int nibble = digit(c);
            if (nibble < 0) return false;
            out = (out << 4) | static_cast<uint64_t>(nibble);
        }
        return true;
    };
    uint64_t high = 0, low = 0;
    if (!parse16(text.substr(0, 16), high) || !parse16(text.substr(16, 16), low)) return false;
    hash = Hash128{low, high};
    return true;
}

bool read_file_bytes(const std::string &path, std::vector<uint8_t> &bytes) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return false;
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    if (size < 0) {
        std::fclose(file);
        return false;
    }
    bytes.resize(static_cast<size_t>(size));
    const size_t read = bytes.empty() ? 0 : std::fread(bytes.data(), 1, bytes.size(), file);
    std::fclose(file);
    return read == bytes.size();
}

bool read_file_text(const std::string &path, std::string &text) {
    std::vector<uint8_t> bytes;
    if (!read_file_bytes(path, bytes)) return false;
    text.assign(bytes.begin(), bytes.end());
    return true;
}

amc_status map_code(std::string_view code) {
    if (code == "manifest_missing") return AMC_STATUS_MANIFEST_MISSING;
    if (code == "invalid_manifest") return AMC_STATUS_INVALID_MANIFEST;
    if (code == "dependency_missing") return AMC_STATUS_DEPENDENCY_MISSING;
    if (code == "dependency_conflict") return AMC_STATUS_DEPENDENCY_CONFLICT;
    if (code == "dependency_cycle") return AMC_STATUS_DEPENDENCY_CYCLE;
    if (code == "version_mismatch") return AMC_STATUS_VERSION_MISMATCH;
    if (code == "abi_mismatch") return AMC_STATUS_ABI_MISMATCH;
    if (code == "duplicate_module") return AMC_STATUS_DUPLICATE_MODULE;
    if (code == "capacity_exceeded") return AMC_STATUS_CAPACITY_EXCEEDED;
    if (code == "tier_mismatch") return AMC_STATUS_TIER_MISMATCH;
    return AMC_STATUS_INVALID_MANIFEST;
}

}   // namespace

struct amc_module_impl {
    ABIModule abi;
    std::string path;
    Hash128 build_id{};
    std::string name;
    std::string host;
    std::string loader;
    std::vector<std::string> dependency_names;
    std::vector<amc_plugin_dependency_view> dependencies;
    std::vector<amc_plugin_capability_view> capabilities;
    amc_plugin_view view{};
    bool has_plugin = false;
};

namespace {

amc_module_impl *impl(amc_module *module) { return reinterpret_cast<amc_module_impl *>(module); }

}   // namespace

extern "C" {

amc_status amc_module_open(const char *abix_path, const amc_module_options *options, amc_module **out) {
    if (abix_path == nullptr || out == nullptr) return AMC_STATUS_INVALID_ARGUMENT;
    *out = nullptr;
    if (options != nullptr) {
        if (options->abi_version != 0 && options->abi_version != AMC_PLUGIN_API_VERSION)
            return AMC_STATUS_ABI_VERSION_MISMATCH;
        if (options->struct_size != 0 && options->struct_size != sizeof(amc_module_options))
            return AMC_STATUS_ABI_VERSION_MISMATCH;
    }
    try {
        auto state = std::make_unique<amc_module_impl>();
        state->path = abix_path;
        std::vector<uint8_t> bytes;
        if (!read_file_bytes(state->path, bytes)) return AMC_STATUS_INVALID_ARTIFACT;
        std::string error;
        const std::string_view image(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (!skl::amc::read_abix_bytes(image, state->abi, error)) return AMC_STATUS_INVALID_ARTIFACT;
        // The BuildID lives in the metadata sidecar today. A missing sidecar is
        // not an error: `amc_module_build_id` then reports zero.
        std::string meta;
        if (read_file_text(state->path + ".meta", meta)) {
            try {
                const toml::table document = toml::parse(std::string_view(meta));
                if (const auto build_id = document["metadata"]["build_id"].value<std::string>())
                    (void)parse_hash128(*build_id, state->build_id);
            } catch (const toml::parse_error &) {}
        }
        state->has_plugin = state->abi.plugin.present;
        if (state->has_plugin) {
            state->name = state->abi.package_name;
            state->host = state->abi.plugin.host;
            state->loader = state->abi.plugin.loader;
            for (const auto &requirement : state->abi.plugin.requirements) {
                state->dependency_names.push_back(requirement.interface_name);
                amc_plugin_dependency_view view{};
                view.name = state->dependency_names.back().c_str();
                view.min_version = {
                    requirement.min_version.major, requirement.min_version.minor, requirement.min_version.patch, 0};
                view.max_version = {
                    requirement.max_version.major, requirement.max_version.minor, requirement.max_version.patch, 0};
                view.abi_hash = {requirement.abi_hash.lo, requirement.abi_hash.hi};
                view.flags = AMC_DEP_REQUIRED | (requirement.any_version ? AMC_DEP_ANY_VERSION : 0);
                state->dependencies.push_back(view);
            }
            for (const auto &capability : state->abi.plugin.provides) {
                amc_plugin_capability_view view{};
                for (const auto &record : state->abi.interfaces)
                    if (record.name == capability.interface_name) {
                        view.interface_id = {record.id.lo, record.id.hi};
                        view.interface_version = record.version;
                        break;
                    }
                state->capabilities.push_back(view);
            }
            state->view.abi_version = AMC_PLUGIN_API_VERSION;
            state->view.struct_size = sizeof(amc_plugin_view);
            state->view.name = state->name.c_str();
            skl::amc::SemVer version{};
            std::string version_error;
            (void)skl::amc::plugin::parse_semver(
                state->abi.package_version, version, version_error, "[package].version");
            state->view.version = {version.major, version.minor, version.patch, 0};
            state->view.host = state->host.c_str();
            state->view.loader = state->loader.c_str();
            state->view.tier = static_cast<uint32_t>(state->abi.plugin.tier);
            state->view.metadata_transport = static_cast<uint32_t>(state->abi.plugin.metadata_transport);
            state->view.image_layout = static_cast<uint32_t>(state->abi.plugin.image_layout);
            state->view.has_host_build_id = state->abi.plugin.has_host_build_id;
            state->view.host_build_id = {state->abi.plugin.host_build_id.lo, state->abi.plugin.host_build_id.hi};
            state->view.dependencies = state->dependencies.data();
            state->view.dependency_count = static_cast<uint32_t>(state->dependencies.size());
            state->view.capabilities = state->capabilities.data();
            state->view.capability_count = static_cast<uint32_t>(state->capabilities.size());
        }
        *out = reinterpret_cast<amc_module *>(state.release());
        return AMC_STATUS_OK;
    } catch (...) {
        return AMC_STATUS_INTERNAL;
    }
}

void amc_module_close(amc_module *module) { delete impl(module); }

amc_status amc_module_abi_hash(amc_module *module, uint8_t out[16]) {
    if (module == nullptr || out == nullptr) return AMC_STATUS_INVALID_ARGUMENT;
    try {
        const auto bytes = wire_bytes(skl::amc::abi_hash(impl(module)->abi));
        std::memcpy(out, bytes.data(), bytes.size());
        return AMC_STATUS_OK;
    } catch (...) {
        return AMC_STATUS_INTERNAL;
    }
}

amc_status amc_module_build_id(amc_module *module, uint8_t out[16]) {
    if (module == nullptr || out == nullptr) return AMC_STATUS_INVALID_ARGUMENT;
    const auto bytes = wire_bytes(impl(module)->build_id);
    std::memcpy(out, bytes.data(), bytes.size());
    return AMC_STATUS_OK;
}

amc_status amc_module_plugin(amc_module *module, amc_plugin_view *out) {
    if (module == nullptr || out == nullptr) return AMC_STATUS_INVALID_ARGUMENT;
    if (!impl(module)->has_plugin) {
        std::memset(out, 0, sizeof(*out));
        return AMC_STATUS_MANIFEST_MISSING;
    }
    *out = impl(module)->view;
    return AMC_STATUS_OK;
}

amc_status amc_plugin_check(
    amc_module *host, amc_module *module, const amc_check_options *options, amc_check_report *out) {
    if (host == nullptr || module == nullptr || out == nullptr) return AMC_STATUS_INVALID_ARGUMENT;
    std::memset(out, 0, sizeof(*out));
    out->abi_version = AMC_PLUGIN_API_VERSION;
    out->struct_size = sizeof(amc_check_report);
    out->status = AMC_STATUS_OK;
    if (options != nullptr) {
        if (options->abi_version != 0 && options->abi_version != AMC_PLUGIN_API_VERSION) {
            out->status = AMC_STATUS_ABI_VERSION_MISMATCH;
            std::snprintf(out->message, sizeof(out->message), "check options abi_version mismatch");
            return out->status;
        }
        if (options->struct_size != 0 && options->struct_size != sizeof(amc_check_options)) {
            out->status = AMC_STATUS_ABI_VERSION_MISMATCH;
            std::snprintf(out->message, sizeof(out->message), "check options struct_size mismatch");
            return out->status;
        }
    }
    try {
        std::vector<skl::amc::plugin::PluginArtifactRef> candidates{
            {  &impl(host)->abi,   impl(host)->path},
            {&impl(module)->abi, impl(module)->path},
        };
        skl::amc::plugin::PluginGraphOptions graph;
        graph.host = &impl(host)->abi;
        if (options != nullptr && options->has_build_id) {
            graph.has_build_id = true;
            graph.build_id = Hash128{options->build_id.lo, options->build_id.hi};
        }
        skl::amc::diagnostics::DiagnosticList diagnostics;
        const bool ok =
            skl::amc::plugin::check_plugin_graph(impl(module)->abi, impl(module)->path, candidates, graph, diagnostics);
        if (ok) return AMC_STATUS_OK;
        for (const auto &diagnostic : diagnostics) {
            if (diagnostic.severity != skl::amc::diagnostics::Severity::ERROR) continue;
            out->status = map_code(diagnostic.code);
            std::snprintf(out->message, sizeof(out->message), "%s", diagnostic.message.c_str());
            return out->status;
        }
        out->status = AMC_STATUS_INVALID_MANIFEST;
        std::snprintf(out->message, sizeof(out->message), "plugin check failed without a diagnostic");
        return out->status;
    } catch (...) {
        out->status = AMC_STATUS_INTERNAL;
        std::snprintf(out->message, sizeof(out->message), "internal error");
        return out->status;
    }
}

}   // extern "C"

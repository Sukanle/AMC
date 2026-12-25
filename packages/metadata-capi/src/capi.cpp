// AMC metadata C ABI implementation. The translated unit is C++ internally,
// but the boundary is C only: opaque handle, versioned options structs,
// borrowed views and no exception crossing.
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

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "SKL/AMC/Metadata/CAPI.h"
#include "SKL/ABIX/CABI/Loader.h"

module skl.amc.metadata_capi;

import skl.amc.artifact;
import skl.amc.core;
import skl.amc.platform;

namespace {

using skl::amc::ABIModule;
using skl::amc::CAbiExportLookup;
using skl::amc::CAbiExportLookupStatus;
using skl::amc::Hash128;
using skl::amc::MetadataHeader;
using skl::amc::MetadataOptions;

struct amc_metadata_impl {
    std::vector<uint8_t> region;
    std::string name;
    std::string symbol;
    ABIModule module;
    bool module_loaded = false;
};

struct amc_library_impl {
    std::string path;
    amc_metadata *metadata = nullptr;
    ::abix_module *native = nullptr;
};

bool read_file_bytes(const char *path, std::vector<uint8_t> &bytes) {
    std::FILE *file = std::fopen(path, "rb");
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

bool options_valid(const amc_metadata_options *options, amc_metadata_status &status) {
    if (options == nullptr) return true;
    if (options->abi_version != 0 && options->abi_version != AMC_METADATA_API_VERSION) {
        status = AMC_METADATA_ABI_VERSION_MISMATCH;
        return false;
    }
    if (options->struct_size != 0 && options->struct_size != sizeof(amc_metadata_options)) {
        status = AMC_METADATA_ABI_VERSION_MISMATCH;
        return false;
    }
    return true;
}

amc_metadata_impl *impl(amc_metadata *metadata) { return reinterpret_cast<amc_metadata_impl *>(metadata); }
amc_library_impl *impl(amc_library *library) { return reinterpret_cast<amc_library_impl *>(library); }

amc_metadata_status read_metadata_region(const char *source_path, std::vector<uint8_t> &region, std::string &error) {
    std::vector<uint8_t> bytes;
    if (!read_file_bytes(source_path, bytes)) return AMC_METADATA_IO;
    if (skl::amc::is_binary(bytes.data(), bytes.size())) {
        if (!skl::amc::find_binary_section(bytes.data(), bytes.size(), ".abix.metadata", region, error))
            return AMC_METADATA_INVALID_ARTIFACT;
    } else {
        ABIModule module;
        const std::string_view image(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (!skl::amc::read_abix_bytes(image, module, error)) return AMC_METADATA_INVALID_ARTIFACT;
        const MetadataOptions metadata_options;
        if (!skl::amc::build_metadata_region(module, metadata_options, region, error)) return AMC_METADATA_INTERNAL;
    }
    if (!skl::amc::verify_metadata_region(region, error)) return AMC_METADATA_INVALID_REGION;
    return AMC_METADATA_OK;
}

amc_metadata_status lookup_export_impl(
    amc_metadata_impl &state, amc_metadata_hash128 signature, const char *canonical_name, amc_metadata_export *out) {
    if (out != nullptr) std::memset(out, 0, sizeof(*out));
    if (out == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    state.name.clear();
    state.symbol.clear();
    const Hash128 hash{signature.lo, signature.hi};
    const std::string name = canonical_name == nullptr ? std::string{} : std::string(canonical_name);
    CAbiExportLookup result;
    std::string error;
    if (!skl::amc::lookup_c_abi_export(state.region, hash, name, result, error)) {
        if (!name.empty() && error.find("has no names") != std::string::npos) return AMC_METADATA_NO_NAMES;
        return AMC_METADATA_INVALID_REGION;
    }
    out->hash_candidates = result.hash_candidates;
    out->full_matches = result.full_matches;
    if (result.status == CAbiExportLookupStatus::FOUND) {
        out->signature = {result.function.signature.lo, result.function.signature.hi};
        out->return_type = {result.function.return_type.lo, result.function.return_type.hi};
        out->function_index = result.function.function_index;
        out->symbol_index = result.function.symbol_index;
        out->calling_convention = result.function.calling_convention;
        out->flags = result.function.flags;
        state.name = result.function.name;
        state.symbol = result.function.symbol;
        out->name = state.name.empty() ? nullptr : state.name.c_str();
        out->symbol = state.symbol.empty() ? nullptr : state.symbol.c_str();
        return AMC_METADATA_OK;
    }
    return result.status == CAbiExportLookupStatus::AMBIGUOUS ? AMC_METADATA_AMBIGUOUS : AMC_METADATA_NOT_FOUND;
}

amc_metadata_status ensure_module(amc_metadata_impl &state) {
    if (state.module_loaded) return AMC_METADATA_OK;
    std::string error;
    if (!skl::amc::module_from_region(state.region, state.module, error)) return AMC_METADATA_INVALID_REGION;
    state.module_loaded = true;
    return AMC_METADATA_OK;
}

void fill_type(const skl::amc::Type &type, amc_metadata_type *out) {
    if (out == nullptr) return;
    std::memset(out, 0, sizeof(*out));
    out->type_id = {type.id.lo, type.id.hi};
    out->layout_hash = {type.layout_hash.lo, type.layout_hash.hi};
    out->name = type.name.empty() ? nullptr : type.name.c_str();
    out->size = type.size;
    out->align = type.align == 0 ? 1 : type.align;
    out->kind = static_cast<uint32_t>(type.kind);
    out->field_count = type.field_count;
}

}   // namespace

extern "C" {

amc_metadata_status amc_metadata_open(
    const char *source_path, const amc_metadata_options *options, amc_metadata **out) {
    if (out == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    *out = nullptr;
    if (source_path == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    if (amc_metadata_status status = AMC_METADATA_OK; !options_valid(options, status)) return status;
    try {
        amc_metadata_impl state;
        std::string error;
        const amc_metadata_status status = read_metadata_region(source_path, state.region, error);
        if (status != AMC_METADATA_OK) return status;
        auto owned = std::make_unique<amc_metadata_impl>(std::move(state));
        *out = reinterpret_cast<amc_metadata *>(owned.release());
        return AMC_METADATA_OK;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

amc_metadata_status amc_metadata_open_region(
    const unsigned char *data, size_t size, const amc_metadata_options *options, amc_metadata **out) {
    if (out == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    *out = nullptr;
    if (data == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    if (amc_metadata_status status = AMC_METADATA_OK; !options_valid(options, status)) return status;
    try {
        amc_metadata_impl state;
        state.region.assign(data, data + size);
        std::string error;
        if (!skl::amc::verify_metadata_region(state.region, error)) return AMC_METADATA_INVALID_REGION;
        auto owned = std::make_unique<amc_metadata_impl>(std::move(state));
        *out = reinterpret_cast<amc_metadata *>(owned.release());
        return AMC_METADATA_OK;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

void amc_metadata_close(amc_metadata *metadata) { delete impl(metadata); }

amc_metadata_status amc_metadata_lookup_export(
    amc_metadata *metadata, amc_metadata_hash128 signature, const char *canonical_name, amc_metadata_export *out) {
    if (out != nullptr) std::memset(out, 0, sizeof(*out));
    if (metadata == nullptr || out == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    try {
        return lookup_export_impl(*impl(metadata), signature, canonical_name, out);
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

amc_metadata_status amc_metadata_lookup_type(
    amc_metadata *metadata, amc_metadata_hash128 type_id, amc_metadata_type *out) {
    if (out != nullptr) std::memset(out, 0, sizeof(*out));
    if (metadata == nullptr || out == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    try {
        amc_metadata_impl *state = impl(metadata);
        if (const amc_metadata_status status = ensure_module(*state); status != AMC_METADATA_OK) return status;
        const Hash128 id{type_id.lo, type_id.hi};
        const skl::amc::Type *match = nullptr;
        uint32_t matches = 0;
        for (const auto &type : state->module.types)
            if (type.id == id) {
                if (match == nullptr) match = &type;
                ++matches;
            }
        if (matches == 0) return AMC_METADATA_NOT_FOUND;
        if (matches > 1) return AMC_METADATA_AMBIGUOUS;
        fill_type(*match, out);
        return AMC_METADATA_OK;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

amc_metadata_status amc_metadata_lookup_type_by_name(amc_metadata *metadata, const char *name, amc_metadata_type *out) {
    if (out != nullptr) std::memset(out, 0, sizeof(*out));
    if (metadata == nullptr || out == nullptr || name == nullptr || name[0] == '\0')
        return AMC_METADATA_INVALID_ARGUMENT;
    try {
        amc_metadata_impl *state = impl(metadata);
        MetadataHeader header;
        std::string error;
        if (!skl::amc::read_metadata_header(state->region, header, error)) return AMC_METADATA_INVALID_REGION;
        if (header.names_size == 0) return AMC_METADATA_NO_NAMES;
        if (const amc_metadata_status status = ensure_module(*state); status != AMC_METADATA_OK) return status;
        const std::string wanted(name);
        const skl::amc::Type *match = nullptr;
        uint32_t matches = 0;
        for (const auto &type : state->module.types)
            if (type.name == wanted) {
                if (match == nullptr) match = &type;
                ++matches;
            }
        if (matches == 0) return AMC_METADATA_NOT_FOUND;
        if (matches > 1) return AMC_METADATA_AMBIGUOUS;
        fill_type(*match, out);
        return AMC_METADATA_OK;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

amc_metadata_status amc_metadata_verify_type(amc_metadata *metadata, amc_metadata_hash128 type_id,
    uint32_t expected_size, uint32_t expected_align, amc_metadata_type *out) {
    amc_metadata_type local{};
    const amc_metadata_status status = amc_metadata_lookup_type(metadata, type_id, &local);
    if (status != AMC_METADATA_OK) return status;
    if (out != nullptr) *out = local;
    if (local.size != expected_size || local.align != expected_align) return AMC_METADATA_LAYOUT_MISMATCH;
    return AMC_METADATA_OK;
}

amc_metadata_status amc_library_open(const char *library_path, const amc_metadata_options *options, amc_library **out) {
    if (out == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    *out = nullptr;
    if (library_path == nullptr || library_path[0] == '\0') return AMC_METADATA_INVALID_ARGUMENT;
    if (amc_metadata_status status = AMC_METADATA_OK; !options_valid(options, status)) return status;
    try {
        if (abix_loader_api_version() != ABIX_LOADER_API_VERSION) return AMC_METADATA_ABI_VERSION_MISMATCH;
        amc_metadata *metadata = nullptr;
        const amc_metadata_status metadata_status = amc_metadata_open(library_path, options, &metadata);
        if (metadata_status != AMC_METADATA_OK) return metadata_status;
        ::abix_module *native = nullptr;
        if (abix_module_open(library_path, nullptr, &native) != ABIX_SUCCESS || native == nullptr) {
            amc_metadata_close(metadata);
            return AMC_METADATA_INVALID_ARTIFACT;
        }
        auto library = std::make_unique<amc_library_impl>();
        library->path = library_path;
        library->metadata = metadata;
        library->native = native;
        *out = reinterpret_cast<amc_library *>(library.release());
        return AMC_METADATA_OK;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

void amc_library_close(amc_library *library) {
    amc_library_impl *state = impl(library);
    if (state == nullptr) return;
    amc_metadata_close(state->metadata);
    if (state->native != nullptr) (void)abix_module_close(state->native);
    delete state;
}

amc_metadata_status amc_library_reload(amc_library *library) {
    if (library == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    try {
        amc_library_impl *state = impl(library);
        // Validate the new metadata region before touching the live image: a
        // broken or mismatched artifact leaves both the image and metadata
        // untouched.
        amc_metadata *new_metadata = nullptr;
        const amc_metadata_status metadata_status = amc_metadata_open(state->path.c_str(), nullptr, &new_metadata);
        if (metadata_status != AMC_METADATA_OK) return metadata_status;
        // The loader's dlopen is path-based: on POSIX a still-loaded image keeps
        // satisfying an open of the same path, so release the old handle first.
        // The path is now new-inode-replaced, so opening it maps the new image.
        if (state->native != nullptr) {
            (void)abix_module_close(state->native);
            state->native = nullptr;
        }
        ::abix_module *new_native = nullptr;
        if (abix_module_open(state->path.c_str(), nullptr, &new_native) != ABIX_SUCCESS || new_native == nullptr) {
            // The metadata was valid but the image could not be mapped. Try to
            // restore the previous image if the file on disk still maps; the
            // previous metadata stays authoritative either way.
            ::abix_module *restored = nullptr;
            if (abix_module_open(state->path.c_str(), nullptr, &restored) == ABIX_SUCCESS && restored != nullptr)
                state->native = restored;
            amc_metadata_close(new_metadata);
            return AMC_METADATA_INVALID_ARTIFACT;
        }
        amc_metadata *old_metadata = state->metadata;
        state->metadata = new_metadata;
        state->native = new_native;
        amc_metadata_close(old_metadata);
        return AMC_METADATA_OK;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

amc_metadata_status amc_library_lookup_export(amc_library *library, amc_metadata_hash128 signature,
    const char *canonical_name, amc_metadata_export *out, void **fn) {
    if (out != nullptr) std::memset(out, 0, sizeof(*out));
    if (fn != nullptr) *fn = nullptr;
    if (library == nullptr || out == nullptr) return AMC_METADATA_INVALID_ARGUMENT;
    try {
        amc_library_impl *state = impl(library);
        const amc_metadata_status status = amc_metadata_lookup_export(state->metadata, signature, canonical_name, out);
        if (status != AMC_METADATA_OK || fn == nullptr) return status;
        if (out->symbol == nullptr || out->symbol[0] == '\0') return AMC_METADATA_SYMBOL_UNAVAILABLE;
        void *resolved = nullptr;
        const abix_status loader_status = abix_module_resolve(state->native, out->symbol, &resolved);
        if (loader_status != ABIX_SUCCESS || resolved == nullptr) return AMC_METADATA_SYMBOL_UNAVAILABLE;
        *fn = resolved;
        return AMC_METADATA_OK;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

amc_metadata_status amc_library_resolve_symbol(amc_library *library, const char *symbol, void **fn) {
    if (fn != nullptr) *fn = nullptr;
    if (library == nullptr || symbol == nullptr || symbol[0] == '\0' || fn == nullptr)
        return AMC_METADATA_INVALID_ARGUMENT;
    try {
        amc_library_impl *state = impl(library);
        void *resolved = nullptr;
        const abix_status status = abix_module_resolve(state->native, symbol, &resolved);
        if (status == ABIX_SUCCESS && resolved != nullptr) {
            *fn = resolved;
            return AMC_METADATA_OK;
        }
        return status == ABIX_ERROR_NOT_FOUND ? AMC_METADATA_NOT_FOUND : AMC_METADATA_SYMBOL_UNAVAILABLE;
    } catch (...) {
        return AMC_METADATA_INTERNAL;
    }
}

amc_metadata *amc_library_metadata(amc_library *library) {
    if (library == nullptr) return nullptr;
    return impl(library)->metadata;
}

}   // extern "C"

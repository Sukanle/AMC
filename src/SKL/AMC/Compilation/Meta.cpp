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
import skl.amc.compilation;

import skl.amc.artifact;

import skl.amc.core;

#include <filesystem>
#include <string>
#include <utility>
#include <cstdint>
#include "SKL/AMC/Private/Support/File.h"


#include <string_view>
#include <vector>

#include <format>
#include <toml++/toml.h>

namespace skl::amc::compilation {
namespace {

bool parse_hash128_hi_lo(std::string_view text, Hash128 &value) {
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
    value = Hash128{low, high};
    return true;
}

}   // namespace

bool write_abix_meta(const ABIModule &module, const std::filesystem::path &artifact, std::string &error) {
    MetadataOptions options;
    std::vector<uint8_t> region;
    if (!build_metadata_region(module, options, region, error)) return false;
    MetadataHeader header;
    if (!read_metadata_header(region, header, error)) return false;
    const std::string path = artifact.string() + ".meta";
    if (auto err = amc::support::write_text_file(path, metadata_meta_document(module, header))) {
        error = "cannot write metadata output: " + path + ": " + amc::support::error_message(std::move(err));
        return false;
    }
    return true;
}

bool read_abix_meta_identity(
    const std::filesystem::path &artifact, Hash128 &abi_hash, Hash128 &metadata_id, std::string &error) {
    error.clear();
    const std::string path = artifact.string() + ".meta";
    if (!amc::support::path_exists(path)) return false;

    auto text = amc::support::read_text_file(path);
    if (!text) {
        error = std::format("cannot read {}: {}", path, text.getError().message());
        return false;
    }

    toml::table document;
    try {
        document = toml::parse(std::string_view(*text));
    } catch (const toml::parse_error &parse_error) {
        error = std::format("{} is not valid TOML: {}", path, parse_error.description());
        return false;
    }

    const auto abi_text = document["package"]["abi_hash"].value<std::string>();
    const auto image_text = document["metadata"]["metadata_id"].value<std::string>();
    if (!abi_text || !image_text) {
        error = std::format("{} is missing [package].abi_hash or [metadata].metadata_id", path);
        return false;
    }

    Hash128 parsed_abi{}, parsed_image{};
    if (!parse_hash128_hi_lo(*abi_text, parsed_abi)) {
        error = std::format("{} has a malformed [package].abi_hash", path);
        return false;
    }
    if (!parse_hash128_hi_lo(*image_text, parsed_image)) {
        error = std::format("{} has a malformed [metadata].metadata_id", path);
        return false;
    }
    abi_hash = parsed_abi;
    metadata_id = parsed_image;
    return true;
}

}   // namespace skl::amc::compilation

// AMOD-06: the distribution bundle and detached-signature binding.
//
// AMC defines the container and the digest binding. It does not implement a
// signature algorithm and never manages keys: `verify_signature_binding` only
// proves that the envelope names these bytes, and the host's
// `abix_integrity_provider.verify` still has to verify the signature itself.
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
#include <string_view>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <utility>
#include <vector>

namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "SKL/AMC/Macros.h"

module skl.amc.plugin;
import skl.amc.core;

namespace skl::amc::plugin {

namespace {

constexpr char kMagic[8] = {'A', 'B', 'I', 'X', 'B', 'N', 'D', 'L'};
constexpr uint32_t kFormatVersion = 1;
constexpr uint16_t kDigestAlgorithmSha256 = 1;
constexpr uint32_t kHeaderSize = 132;
constexpr uint32_t kEntrySize = 56;
constexpr uint32_t kMaxEntries = 32;
constexpr size_t kDigestOffset = 100;   // bundle_digest starts here

constexpr size_t kOffsetVersion = 8;
constexpr size_t kOffsetAlgorithm = 12;
constexpr size_t kOffsetReserved = 14;
constexpr size_t kOffsetFlags = 16;
constexpr size_t kOffsetEntryCount = 20;
constexpr size_t kOffsetDirectory = 24;
constexpr size_t kOffsetNames = 28;
constexpr size_t kOffsetData = 32;
constexpr size_t kOffsetArtifactDigest = 36;
constexpr size_t kOffsetImageDigest = 68;

// A self-contained SHA-256 so the plugin package (and the C ABI that links
// it) stays LLVM-free. This is the standard algorithm, not a new design.
std::array<uint8_t, 32> sha256(std::string_view bytes) {
    static constexpr uint32_t kRound[64] = {0X428A2F98U, 0X71374491U, 0XB5C0FBCFU, 0XE9B5DBA5U, 0X3956C25BU,
        0X59F111F1U, 0X923F82A4U, 0XAB1C5ED5U, 0XD807AA98U, 0X12835B01U, 0X243185BEU, 0X550C7DC3U, 0X72BE5D74U,
        0X80DEB1FEU, 0X9BDC06A7U, 0XC19BF174U, 0XE49B69C1U, 0XEFBE4786U, 0X0FC19DC6U, 0X240CA1CCU, 0X2DE92C6FU,
        0X4A7484AAU, 0X5CB0A9DCU, 0X76F988DAU, 0X983E5152U, 0XA831C66DU, 0XB00327C8U, 0XBF597FC7U, 0XC6E00BF3U,
        0XD5A79147U, 0X06CA6351U, 0X14292967U, 0X27B70A85U, 0X2E1B2138U, 0X4D2C6DFCU, 0X53380D13U, 0X650A7354U,
        0X766A0ABBU, 0X81C2C92EU, 0X92722C85U, 0XA2BFE8A1U, 0XA81A664BU, 0XC24B8B70U, 0XC76C51A3U, 0XD192E819U,
        0XD6990624U, 0XF40E3585U, 0X106AA070U, 0X19A4C116U, 0X1E376C08U, 0X2748774CU, 0X34B0BCB5U, 0X391C0CB3U,
        0X4ED8AA4AU, 0X5B9CCA4FU, 0X682E6FF3U, 0X748F82EEU, 0X78A5636FU, 0X84C87814U, 0X8CC70208U, 0X90BEFFFAU,
        0XA4506CEBU, 0XBEF9A3F7U, 0XC67178F2U};
    const auto rotr = [](uint32_t value, unsigned bits) { return (value >> bits) | (value << (32 - bits)); };
    uint32_t h[8] = {
        0X6A09E667U, 0XBB67AE85U, 0X3C6EF372U, 0XA54FF53AU, 0X510E527FU, 0X9B05688CU, 0X1F83D9ABU, 0X5BE0CD19U};
    std::vector<uint8_t> data(bytes.begin(), bytes.end());
    const uint64_t bit_length = static_cast<uint64_t>(bytes.size()) * 8;
    data.push_back(0X80);
    while (data.size() % 64 != 56)
        data.push_back(0);
    for (int i = 7; i >= 0; --i)
        data.push_back(static_cast<uint8_t>(bit_length >> (i * 8)));
    for (size_t offset = 0; offset < data.size(); offset += 64) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            const size_t p = offset + static_cast<size_t>(i) * 4;
            w[i] = (static_cast<uint32_t>(data[p]) << 24)
                 | (static_cast<uint32_t>(data[p + 1]) << 16)
                 | (static_cast<uint32_t>(data[p + 2]) << 8)
                 | static_cast<uint32_t>(data[p + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t temp1 = hh + s1 + ch + kRound[i] + w[i];
            const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = s0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }
    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 4; ++j)
            out[static_cast<size_t>(i * 4 + j)] = static_cast<uint8_t>(h[i] >> ((3 - j) * 8));
    return out;
}

void put_u16(std::vector<uint8_t> &bytes, uint16_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8));
}

void put_u32(std::vector<uint8_t> &bytes, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        bytes.push_back(static_cast<uint8_t>(value >> (i * 8)));
}

bool read_u16(std::string_view bytes, size_t &offset, uint16_t &value) {
    if (offset + 2 > bytes.size()) return false;
    value = static_cast<uint16_t>(static_cast<uint8_t>(bytes[offset]))
          | static_cast<uint16_t>(static_cast<uint8_t>(bytes[offset + 1]) << 8);
    offset += 2;
    return true;
}

bool read_u32(std::string_view bytes, size_t &offset, uint32_t &value) {
    if (offset + 4 > bytes.size()) return false;
    value = 0;
    for (int i = 0; i < 4; ++i)
        value |= static_cast<uint32_t>(static_cast<uint8_t>(bytes[offset + i])) << (i * 8);
    offset += 4;
    return true;
}

bool in_bounds(size_t offset, size_t length, size_t size) { return offset <= size && length <= size - offset; }

std::string role_name(BundleRole role) {
    switch (role) {
        case BundleRole::PAYLOAD:  return "payload";
        case BundleRole::ARTIFACT: return "artifact";
        case BundleRole::META:     return "meta";
        case BundleRole::MANIFEST: return "manifest";
    }
    return "unknown";
}

bool valid_role(uint32_t role) {
    return role >= static_cast<uint32_t>(BundleRole::PAYLOAD) && role <= static_cast<uint32_t>(BundleRole::MANIFEST);
}

}   // namespace

std::string bundle_digest_hex(const std::array<uint8_t, 32> &digest) {
    std::string out;
    out.reserve(64);
    for (const uint8_t byte : digest)
        out += std::format("{:02x}", static_cast<unsigned>(byte));
    return out;
}

bool write_bundle(
    const std::vector<BundleMember> &input, std::vector<uint8_t> &out, BundleDigests &digests, std::string &error) {
    out.clear();
    error.clear();
    if (input.size() > kMaxEntries) {
        error = "a bundle holds at most 32 members";
        return false;
    }
    std::vector<BundleMember> members = input;
    std::sort(
        members.begin(), members.end(), [](const BundleMember &a, const BundleMember &b) { return a.name < b.name; });
    uint32_t payload_count = 0, artifact_count = 0, meta_count = 0, manifest_count = 0;
    for (size_t i = 0; i < members.size(); ++i) {
        const auto &member = members[i];
        if (member.name.empty() || member.name.size() > 255) {
            error = "a bundle member needs a non-empty name of at most 255 bytes";
            return false;
        }
        if (i != 0 && members[i - 1].name == member.name) {
            error = "duplicate bundle member: " + member.name;
            return false;
        }
        if (member.bytes.empty()) {
            error = "bundle member is empty: " + member.name;
            return false;
        }
        switch (member.role) {
            case BundleRole::PAYLOAD:  ++payload_count; break;
            case BundleRole::ARTIFACT: ++artifact_count; break;
            case BundleRole::META:     ++meta_count; break;
            case BundleRole::MANIFEST: ++manifest_count; break;
        }
    }
    if (payload_count != 1 || artifact_count != 1 || meta_count != 1) {
        error = "a bundle needs exactly one payload, one artifact and one meta member";
        return false;
    }
    if (manifest_count > 1) {
        error = "a bundle holds at most one manifest member";
        return false;
    }

    size_t total_names = 0;
    for (const auto &member : members)
        total_names += member.name.size() + 1;
    const size_t names_offset = kHeaderSize + members.size() * kEntrySize;
    const size_t data_offset = names_offset + total_names;

    std::vector<uint8_t> bytes;
    bytes.insert(bytes.end(), std::begin(kMagic), std::end(kMagic));
    put_u32(bytes, kFormatVersion);
    put_u16(bytes, kDigestAlgorithmSha256);
    put_u16(bytes, 0);
    put_u32(bytes, 0);
    put_u32(bytes, static_cast<uint32_t>(members.size()));
    put_u32(bytes, kHeaderSize);
    put_u32(bytes, static_cast<uint32_t>(names_offset));
    put_u32(bytes, static_cast<uint32_t>(data_offset));
    bytes.resize(kHeaderSize, 0);

    std::vector<uint8_t> name_pool;
    std::vector<uint8_t> data;
    std::vector<uint8_t> directory;
    directory.reserve(members.size() * kEntrySize);
    for (const auto &member : members) {
        const uint32_t name_offset = static_cast<uint32_t>(names_offset + name_pool.size());
        name_pool.insert(name_pool.end(), member.name.begin(), member.name.end());
        name_pool.push_back(0);
        const uint32_t member_data_offset = static_cast<uint32_t>(data_offset + data.size());
        const auto digest =
            sha256(std::string_view(reinterpret_cast<const char *>(member.bytes.data()), member.bytes.size()));
        put_u32(directory, name_offset);
        put_u32(directory, static_cast<uint32_t>(member.name.size()));
        put_u32(directory, member_data_offset);
        put_u32(directory, static_cast<uint32_t>(member.bytes.size()));
        put_u32(directory, static_cast<uint32_t>(member.role));
        put_u32(directory, 0);
        directory.insert(directory.end(), digest.begin(), digest.end());
        data.insert(data.end(), member.bytes.begin(), member.bytes.end());
    }
    for (const auto &member : members) {
        if (member.role == BundleRole::PAYLOAD)
            digests.artifact =
                sha256(std::string_view(reinterpret_cast<const char *>(member.bytes.data()), member.bytes.size()));
        else if (member.role == BundleRole::ARTIFACT)
            digests.image =
                sha256(std::string_view(reinterpret_cast<const char *>(member.bytes.data()), member.bytes.size()));
    }
    bytes.insert(bytes.end(), directory.begin(), directory.end());
    bytes.insert(bytes.end(), name_pool.begin(), name_pool.end());
    bytes.insert(bytes.end(), data.begin(), data.end());
    std::memcpy(bytes.data() + kOffsetArtifactDigest, digests.artifact.data(), 32);
    std::memcpy(bytes.data() + kOffsetImageDigest, digests.image.data(), 32);
    // The container digest covers the final header (including the two role
    // digests) with its own field left zero.
    digests.bundle = sha256(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
    std::memcpy(bytes.data() + kDigestOffset, digests.bundle.data(), 32);
    out = std::move(bytes);
    return true;
}

bool read_bundle(
    std::string_view bytes, std::vector<BundleMember> &members, BundleDigests &digests, std::string &error) {
    members.clear();
    digests = {};
    error.clear();
    if (bytes.size() < kHeaderSize || std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0) {
        error = "not an .abixbundle container";
        return false;
    }
    size_t offset = kOffsetVersion;
    uint32_t version = 0, flags = 0, entry_count = 0, directory = 0, names = 0, data = 0;
    uint16_t algorithm = 0, reserved = 0;
    if (!read_u32(bytes, offset, version)
        || !read_u16(bytes, offset, algorithm)
        || !read_u16(bytes, offset, reserved)) {
        error = "truncated bundle header";
        return false;
    }
    offset = kOffsetFlags;
    if (!read_u32(bytes, offset, flags)
        || !read_u32(bytes, offset, entry_count)
        || !read_u32(bytes, offset, directory)
        || !read_u32(bytes, offset, names)
        || !read_u32(bytes, offset, data)) {
        error = "truncated bundle header";
        return false;
    }
    if (version != kFormatVersion || algorithm != kDigestAlgorithmSha256 || reserved != 0 || flags != 0) {
        error = "unsupported bundle version, digest algorithm or flags";
        return false;
    }
    if (entry_count == 0
        || entry_count > kMaxEntries
        || directory != kHeaderSize
        || names != directory + entry_count * kEntrySize
        || data < names
        || data > bytes.size()) {
        error = "invalid bundle directory";
        return false;
    }
    std::memcpy(digests.artifact.data(), bytes.data() + kOffsetArtifactDigest, 32);
    std::memcpy(digests.image.data(), bytes.data() + kOffsetImageDigest, 32);
    std::memcpy(digests.bundle.data(), bytes.data() + kDigestOffset, 32);

    std::array<uint8_t, 32> artifact_digest{}, image_digest{};
    uint32_t payload_count = 0, artifact_count = 0, meta_count = 0, manifest_count = 0;
    for (uint32_t i = 0; i < entry_count; ++i) {
        size_t entry = directory + i * kEntrySize;
        uint32_t name_offset = 0, name_length = 0, data_offset = 0, data_length = 0, role = 0, entry_flags = 0;
        if (!read_u32(bytes, entry, name_offset)
            || !read_u32(bytes, entry, name_length)
            || !read_u32(bytes, entry, data_offset)
            || !read_u32(bytes, entry, data_length)
            || !read_u32(bytes, entry, role)
            || !read_u32(bytes, entry, entry_flags)
            || !in_bounds(static_cast<size_t>(name_offset), name_length + 1, bytes.size())
            || name_length == 0
            || name_length > 255
            || name_offset < names
            || name_offset >= data
            || static_cast<size_t>(name_offset) + name_length + 1 > data
            || !in_bounds(static_cast<size_t>(data_offset), data_length, bytes.size())
            || data_offset < data
            || data_length == 0
            || entry_flags != 0
            || !valid_role(role)) {
            error = "invalid bundle member";
            return false;
        }
        if (bytes[name_offset + name_length] != '\0'
            || std::memchr(bytes.data() + name_offset, '\0', name_length) != nullptr) {
            error = "invalid bundle member name";
            return false;
        }
        BundleMember member;
        member.name.assign(bytes.data() + name_offset, name_length);
        member.role = static_cast<BundleRole>(role);
        const std::string_view content = bytes.substr(data_offset, data_length);
        const auto expected = sha256(content);
        if (std::memcmp(expected.data(), bytes.data() + entry, 32) != 0) {
            error = "bundle member digest mismatch: " + member.name;
            return false;
        }
        member.bytes.assign(content.begin(), content.end());
        switch (member.role) {
            case BundleRole::PAYLOAD:
                ++payload_count;
                artifact_digest = expected;
                break;
            case BundleRole::ARTIFACT:
                ++artifact_count;
                image_digest = expected;
                break;
            case BundleRole::META:     ++meta_count; break;
            case BundleRole::MANIFEST: ++manifest_count; break;
        }
        members.push_back(std::move(member));
    }
    if (payload_count != 1 || artifact_count != 1 || meta_count != 1 || manifest_count > 1) {
        error = "bundle roles are incomplete or duplicated";
        return false;
    }
    if (std::memcmp(artifact_digest.data(), digests.artifact.data(), 32) != 0
        || std::memcmp(image_digest.data(), digests.image.data(), 32) != 0) {
        error = "bundle role digests do not match the header";
        return false;
    }
    std::vector<uint8_t> copy(bytes.begin(), bytes.end());
    std::fill(copy.begin() + kDigestOffset, copy.begin() + kDigestOffset + 32, 0);
    const auto actual = sha256(std::string_view(reinterpret_cast<const char *>(copy.data()), copy.size()));
    if (std::memcmp(actual.data(), digests.bundle.data(), 32) != 0) {
        error = "bundle is tampered: container digest mismatch";
        return false;
    }
    return true;
}

namespace {

bool parse_hex32(std::string_view text, std::array<uint8_t, 32> &out) {
    if (text.size() >= 7 && text.substr(0, 7) == "sha256:") text.remove_prefix(7);
    if (text.size() != 64) return false;
    for (size_t i = 0; i < 32; ++i) {
        const auto nibble = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int high = nibble(text[i * 2]), low = nibble(text[i * 2 + 1]);
        if (high < 0 || low < 0) return false;
        out[i] = static_cast<uint8_t>((high << 4) | low);
    }
    return true;
}

}   // namespace

bool parse_signature_envelope(std::string_view text, BundleSignature &signature, std::string &error) {
    signature = {};
    error.clear();
    amc::Json document;
    std::string parse_error;
    if (!amc::parse_json(text, document, parse_error)) {
        error = "signature envelope is not valid JSON: " + parse_error;
        return false;
    }
    const auto *schema = document.find("schema");
    if (schema == nullptr || schema->as_string() != bundle_signature_schema) {
        error = std::format("signature envelope must use schema {}", bundle_signature_schema);
        return false;
    }
    const auto *algorithm = document.find("algorithm");
    const auto *signature_text = document.find("signature");
    const auto *artifact = document.find("artifact_digest");
    const auto *image = document.find("image_digest");
    if (algorithm == nullptr
        || algorithm->as_string().empty()
        || signature_text == nullptr
        || signature_text->as_string().empty()) {
        error = "signature envelope needs algorithm and signature";
        return false;
    }
    if (artifact == nullptr
        || image == nullptr
        || !parse_hex32(artifact->as_string(), signature.artifact_digest)
        || !parse_hex32(image->as_string(), signature.image_digest)) {
        error = "signature envelope needs 32-byte artifact_digest and image_digest";
        return false;
    }
    signature.algorithm = algorithm->as_string();
    signature.signature = signature_text->as_string();
    return true;
}

bool verify_signature_binding(const BundleSignature &signature, const BundleDigests &digests, std::string &error) {
    error.clear();
    if (signature.algorithm.empty() || signature.signature.empty()) {
        error = "signature envelope is incomplete";
        return false;
    }
    if (std::memcmp(signature.artifact_digest.data(), digests.artifact.data(), 32) != 0) {
        error = "signature envelope does not bind the bundle payload digest";
        return false;
    }
    if (std::memcmp(signature.image_digest.data(), digests.image.data(), 32) != 0) {
        error = "signature envelope does not bind the bundle image digest";
        return false;
    }
    return true;
}

}   // namespace skl::amc::plugin

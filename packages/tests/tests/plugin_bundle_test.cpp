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
// AMOD-06: the container is deterministic and tamper-evident; the signature
// envelope only binds digests, it never claims to verify a signature.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

import mcpplibs.mtest;

using mcpplibs::mtest::expect;

import skl.amc.plugin;

namespace {

using skl::amc::plugin::BundleDigests;
using skl::amc::plugin::BundleMember;
using skl::amc::plugin::BundleRole;

std::vector<uint8_t> bytes(std::string_view text) { return std::vector<uint8_t>(text.begin(), text.end()); }

std::vector<BundleMember> members() {
    return {
        {       "mod.so",  BundleRole::PAYLOAD,      bytes("abc")},
        {     "mod.abix", BundleRole::ARTIFACT, bytes("artifact")},
        {"mod.abix.meta",     BundleRole::META,     bytes("meta")},
        { "amc_plugin.c", BundleRole::MANIFEST, bytes("manifest")},
    };
}

constexpr const char *kPayloadDigest = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr const char *kImageDigest = "c7c5c1d70c5dec4416ab6158afd0b223ef40c29b1dc1f97ed9428b94d4cadb1c";

bool contains(std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
}

}   // namespace

mcpplibs::mtest::UTest plugin_bundle_test{
    "plugin_bundle_test", [] {
        std::vector<uint8_t> bundle;
        BundleDigests digests;
        std::string error;
        expect(skl::amc::plugin::write_bundle(members(), bundle, digests, error)) << "bundle writes: " << error;
        expect(skl::amc::plugin::bundle_digest_hex(digests.artifact) == kPayloadDigest)
            << "artifact_digest covers the payload bytes";
        expect(skl::amc::plugin::bundle_digest_hex(digests.image) == kImageDigest)
            << "image_digest covers the canonical artifact";

        std::vector<uint8_t> again;
        BundleDigests again_digests;
        expect(skl::amc::plugin::write_bundle(members(), again, again_digests, error)) << "a second bundle writes";
        expect(bundle == again) << "the container is deterministic";
        expect(again_digests.bundle == digests.bundle) << "the container digest is stable";

        std::vector<BundleMember> read;
        BundleDigests read_digests;
        const std::string_view view(reinterpret_cast<const char *>(bundle.data()), bundle.size());
        expect(skl::amc::plugin::read_bundle(view, read, read_digests, error)) << "bundle reads: " << error;
        expect(read.size() == 4) << "all members are read";
        expect(read_digests.artifact == digests.artifact
               && read_digests.image == digests.image
               && read_digests.bundle == digests.bundle)
            << "digests round-trip";

        {
            std::vector<uint8_t> tampered = bundle;
            tampered[tampered.size() - 2] ^= 0XFF;
            std::vector<BundleMember> ignored;
            BundleDigests ignored_digests;
            const std::string_view tampered_view(reinterpret_cast<const char *>(tampered.data()), tampered.size());
            expect(!skl::amc::plugin::read_bundle(tampered_view, ignored, ignored_digests, error))
                << "a modified payload is rejected";
            expect(contains(error, "digest") || contains(error, "tampered")) << "the error names the integrity failure";
        }
        {
            auto incomplete = members();
            incomplete.pop_back();
            incomplete.pop_back();
            std::vector<uint8_t> ignored;
            BundleDigests ignored_digests;
            expect(!skl::amc::plugin::write_bundle(incomplete, ignored, ignored_digests, error))
                << "a bundle without an artifact or meta is rejected";
        }
        {
            const std::string envelope = std::string(
                                             "{\"schema\":\"abix.signature/1\",\"algorithm\":\"ed25519\","
                                             "\"artifact_digest\":\"sha256:")
                                       + kPayloadDigest
                                       + "\",\"image_digest\":\""
                                       + kImageDigest
                                       + "\",\"signature\":\"deadbeef\"}";
            skl::amc::plugin::BundleSignature signature;
            expect(skl::amc::plugin::parse_signature_envelope(envelope, signature, error))
                << "the envelope parses: "
                << error;
            expect(skl::amc::plugin::verify_signature_binding(signature, digests, error))
                << "the envelope binds the bundle: "
                << error;
            signature.artifact_digest[0] ^= 0XFF;
            expect(!skl::amc::plugin::verify_signature_binding(signature, digests, error))
                << "a different payload digest is rejected";
            expect(!skl::amc::plugin::parse_signature_envelope("not json", signature, error))
                << "a raw signature without digest binding is rejected";
        }
    }};

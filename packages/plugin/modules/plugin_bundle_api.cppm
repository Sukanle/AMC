// Interface partition `bundle_api` of skl.amc.plugin.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.plugin:bundle_api;
import std.compat;

import skl.amc.core;

export namespace skl::amc::plugin {

// A deterministic distribution container, not a loadable image. AMC stores the
// bytes it is given: compression or encryption is the distributor's job and
// never changes the digest AMC records.
enum class BundleRole : uint32_t {
    PAYLOAD = 1,    // distributed bytes, possibly encrypted/compressed
    ARTIFACT = 2,   // canonical .abix image
    META = 3,       // .abix.meta sidecar
    MANIFEST = 4,   // optional generated plugin manifest source or descriptor
};

struct BundleMember {
    std::string name;
    BundleRole role = BundleRole::PAYLOAD;
    std::vector<uint8_t> bytes;
};

struct BundleDigests {
    std::array<uint8_t, 32> artifact{};   // SHA-256 of PAYLOAD
    std::array<uint8_t, 32> image{};      // SHA-256 of ARTIFACT
    std::array<uint8_t, 32> bundle{};     // SHA-256 of the whole container
};

// Serialize members into an `.abixbundle`. Exactly one PAYLOAD, ARTIFACT and
// META member is required; MANIFEST is optional. Names are sorted, so the same
// inputs produce the same bytes.
bool write_bundle(
    const std::vector<BundleMember> &members, std::vector<uint8_t> &out, BundleDigests &digests, std::string &error);

// Parse and validate a bundle: header shape, directory bounds, per-member
// SHA-256, the two required role digests and the container digest. Any
// mismatch fails closed.
bool read_bundle(
    std::string_view bytes, std::vector<BundleMember> &members, BundleDigests &digests, std::string &error);

std::string bundle_digest_hex(const std::array<uint8_t, 32> &digest);

// A detached signature envelope. AMC owns the digest binding, never the
// signature algorithm: `signature` is opaque bytes (hex/base64 text) that the
// host passes to `abix_integrity_provider.verify`.
struct BundleSignature {
    std::string algorithm;   // e.g. "ed25519"; must be non-empty
    std::string signature;   // opaque, non-empty
    std::array<uint8_t, 32> artifact_digest{};
    std::array<uint8_t, 32> image_digest{};
};

constexpr const char *bundle_signature_schema = "abix.signature/1";

bool parse_signature_envelope(std::string_view text, BundleSignature &signature, std::string &error);

// Check that the envelope names the bundle it claims to sign. This is a digest
// binding, not cryptographic verification: that belongs to the host's
// `abix_integrity_provider.verify`.
bool verify_signature_binding(const BundleSignature &signature, const BundleDigests &digests, std::string &error);

}   // namespace skl::amc::plugin

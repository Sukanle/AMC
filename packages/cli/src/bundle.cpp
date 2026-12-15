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

// AMOD-06: distribution bundle and detached-signature binding. AMC writes the
// container and checks that a signature envelope names its digests; the
// signature algorithm and key management stay with the distributor.
module;
#include "SKL/AMC/Macros.h"

#include "SKL/AMC/Private/Support/File.h"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <format>
#include <print>

namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"

module skl.amc.cli;
import :private_commandline;
import skl.amc.core;
import skl.amc.plugin;

namespace fs = std::filesystem;

namespace skl::amc::cli {

namespace {

bool read_bytes(const fs::path &path, std::vector<uint8_t> &bytes, std::string &error) {
    auto result = amc::support::read_binary_file(path.string());
    if (!result) {
        error = "cannot read " + path.string() + ": " + result.getError().message();
        return false;
    }
    bytes = std::move(*result);
    return true;
}

std::string default_bundle_name(const fs::path &payload, const std::string &build_id) {
    std::string stem = payload.stem().string();
    if (stem.empty()) stem = "module";
    std::string id = build_id;
    if (id.size() > 2 && id[0] == '0' && (id[1] == 'x' || id[1] == 'X')) id.erase(0, 2);
    if (id.empty()) return stem + ".abixbundle";
    return stem + "-" + id + ".abixbundle";
}

int cmd_bundle(const cmd::ParsedArgs &args) {
    const bool verify = flag(args, "verify");
    const std::string signature_path = value(args, "signature");
    const std::string output = value(args, "output");

    if (verify) {
        const fs::path bundle_path = positional(args, 0);
        if (bundle_path.empty()) return usage_error("bundle --verify expects an .abixbundle");
        if (signature_path.empty()) return usage_error("bundle --verify requires --signature");
        std::vector<uint8_t> bytes;
        std::string error;
        if (!read_bytes(bundle_path, bytes, error)) return fail(amc::ErrorCategory::IO, "bundle", error);
        std::vector<amc::plugin::BundleMember> members;
        amc::plugin::BundleDigests digests;
        const std::string_view view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (!amc::plugin::read_bundle(view, members, digests, error))
            return fail(amc::ErrorCategory::VALIDATION, "bundle", error, bundle_path.string());
        auto signature_text = amc::support::read_text_file(signature_path);
        if (!signature_text)
            return fail(amc::ErrorCategory::IO, "bundle",
                "cannot read signature: " + signature_text.getError().message(), signature_path);
        amc::plugin::BundleSignature signature;
        if (!amc::plugin::parse_signature_envelope(*signature_text, signature, error))
            return fail(amc::ErrorCategory::VALIDATION, "bundle", error, signature_path);
        if (!amc::plugin::verify_signature_binding(signature, digests, error))
            return fail(amc::ErrorCategory::VALIDATION, "bundle", error, bundle_path.string());
        std::print(
            "artifact_digest=sha256:{}\nimage_digest=sha256:{}\nbundle_digest=sha256:{}\n"
            "signature: digest binding verified; cryptographic verification belongs to the host "
            "abix_integrity_provider.verify\n",
            amc::plugin::bundle_digest_hex(digests.artifact), amc::plugin::bundle_digest_hex(digests.image),
            amc::plugin::bundle_digest_hex(digests.bundle));
        return 0;
    }

    const fs::path payload = positional(args, 0);
    const fs::path artifact = positional(args, 1);
    const fs::path meta = positional(args, 2);
    if (payload.empty() || artifact.empty() || meta.empty())
        return usage_error("bundle expects <payload> <artifact.abix> <artifact.abix.meta>");
    const std::string manifest = value(args, "manifest");
    const std::string build_id = value(args, "build-id");

    std::vector<amc::plugin::BundleMember> members;
    std::string error;
    const auto add = [&](const fs::path &path, amc::plugin::BundleRole role) {
        amc::plugin::BundleMember member;
        member.name = path.filename().string();
        member.role = role;
        if (!read_bytes(path, member.bytes, error)) return false;
        members.push_back(std::move(member));
        return true;
    };
    if (!add(payload, amc::plugin::BundleRole::PAYLOAD)
        || !add(artifact, amc::plugin::BundleRole::ARTIFACT)
        || !add(meta, amc::plugin::BundleRole::META))
        return fail(amc::ErrorCategory::IO, "bundle", error);
    if (!manifest.empty() && !add(manifest, amc::plugin::BundleRole::MANIFEST))
        return fail(amc::ErrorCategory::IO, "bundle", error);

    std::vector<uint8_t> bundle;
    amc::plugin::BundleDigests digests;
    if (!amc::plugin::write_bundle(members, bundle, digests, error))
        return fail(amc::ErrorCategory::VALIDATION, "bundle", error);

    fs::path target = output;
    if (target.empty())
        target = default_bundle_name(payload, build_id);
    else if (amc::support::is_directory(target.string()) || output.back() == '/' || output.back() == '\\')
        target /= default_bundle_name(payload, build_id);
    if (!target.parent_path().empty()) {
        if (auto err = amc::support::make_directories(target.parent_path().string()))
            return fail(amc::ErrorCategory::IO, "bundle", "cannot create output directory",
                target.parent_path().string(), amc::support::error_message(std::move(err)));
    }
    if (auto err = amc::support::write_binary_file(target.string(), bundle))
        return fail(amc::ErrorCategory::IO, "bundle", "cannot write bundle", target.string(),
            amc::support::error_message(std::move(err)));
    std::print("bundle={}\nartifact_digest=sha256:{}\nimage_digest=sha256:{}\nbundle_digest=sha256:{}\n",
        target.string(), amc::plugin::bundle_digest_hex(digests.artifact),
        amc::plugin::bundle_digest_hex(digests.image), amc::plugin::bundle_digest_hex(digests.bundle));
    return 0;
}

}   // namespace

cmd::App make_bundle_app() {
    cmd::App app("bundle");
    app.description("Package a module for distribution or verify its signature binding")
        .arg(cmd::Arg("payload").help("distributed bytes (payload, artifact, meta) or the bundle with --verify"))
        .arg(cmd::Arg("artifact").help("canonical .abix image"))
        .arg(cmd::Arg("meta").help(".abix.meta sidecar"))
        .option(cmd::Option("verify").help("Verify an .abixbundle and its detached signature envelope"))
        .option(cmd::Option("signature")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Detached abix.signature/1 envelope (external signer output)"))
        .option(cmd::Option("manifest")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Optional plugin manifest source to include"))
        .option(cmd::Option("build-id").takes_value().value_name("hex").help("Name the bundle after a BuildID"))
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Output .abixbundle file or directory"))
        .action(cmd_bundle);
    return app;
}

}   // namespace skl::amc::cli

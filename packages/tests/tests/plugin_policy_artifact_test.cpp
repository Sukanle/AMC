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
// AMOD-03: the optional PLUGIN_POLICY section round-trips the distribution
// policy and stays out of ABIHash. An artifact without it is still readable.

#include <cstdio>
#include <filesystem>
#include <string>

import mcpplibs.mtest;

using mcpplibs::mtest::expect;

import skl.amc.core;

namespace {

using skl::amc::ABIModule;
using skl::amc::Hash128;
using skl::amc::ImageLayout;
using skl::amc::MetadataTransport;
using skl::amc::PluginRequirement;
using skl::amc::PluginTier;

ABIModule make_module(bool with_plugin) {
    ABIModule module;
    module.package_name = "better-renderer";
    module.package_version = "1.4.0";
    module.arch = 1;
    module.os = 1;
    module.target_abi = 1;
    module.pointer_bits = 64;
    module.layout_encoding_version = 2;
    if (with_plugin) {
        module.plugin.present = true;
        module.plugin.tier = PluginTier::T4;
        module.plugin.host = "../../kernel/kernel.abix";
        module.plugin.loader = "vendor-aes";
        module.plugin.metadata_transport = MetadataTransport::ENCRYPTED;
        module.plugin.image_layout = ImageLayout::VIRTUALIZED;
        module.plugin.has_host_build_id = true;
        module.plugin.host_build_id = Hash128{0X0807060504030201ULL, 0X100F0E0D0C0B0A09ULL};
        PluginRequirement requirement;
        requirement.interface_name = "IRenderBackend";
        requirement.min_version = {1, 0, 0};
        requirement.max_version = {1, 9, 9};
        requirement.pinned = true;
        requirement.abi_hash = Hash128{0X1111222233334444ULL, 0X5555666677778888ULL};
        module.plugin.requirements.push_back(requirement);
    }
    return module;
}

std::string temp_path(const char *name) {
    return (std::filesystem::temp_directory_path() / (std::string("amc_plugin_policy_") + name)).string();
}

}   // namespace

mcpplibs::mtest::UTest plugin_policy_artifact_test{
    "plugin_policy_artifact_test", [] {
        const std::string with_path = temp_path("with.abix");
        const std::string without_path = temp_path("without.abix");
        const ABIModule with_plugin = make_module(true);
        const ABIModule without_plugin = make_module(false);
        std::string error;
        expect(skl::amc::write_abix(with_plugin, with_path, error)) << "plugin artifact writes: " << error;
        expect(skl::amc::write_abix(without_plugin, without_path, error)) << "plain artifact writes: " << error;

        // Distribution policy is not an ABI fact.
        expect(skl::amc::abi_hash(with_plugin) == skl::amc::abi_hash(without_plugin))
            << "plugin policy does not enter ABIHash";

        ABIModule loaded;
        expect(skl::amc::read_abix(with_path, loaded, error)) << "plugin artifact reads back: " << error;
        expect(loaded.plugin.present) << "the policy section is read";
        expect(loaded.plugin.tier == PluginTier::T4) << "the tier round-trips";
        expect(loaded.plugin.host == "../../kernel/kernel.abix") << "the host round-trips";
        expect(loaded.plugin.loader == "vendor-aes") << "the loader round-trips";
        expect(loaded.plugin.metadata_transport == MetadataTransport::ENCRYPTED) << "the transport round-trips";
        expect(loaded.plugin.image_layout == ImageLayout::VIRTUALIZED) << "the image layout round-trips";
        expect(loaded.plugin.has_host_build_id) << "the build-id flag round-trips";
        expect(loaded.plugin.host_build_id == Hash128{0X0807060504030201ULL, 0X100F0E0D0C0B0A09ULL})
            << "the build id round-trips";
        expect(loaded.plugin.requirements.size() == 1) << "the requirement count round-trips";
        expect(loaded.plugin.requirements[0].interface_name == "IRenderBackend") << "the interface name round-trips";
        expect(loaded.plugin.requirements[0].min_version == skl::amc::SemVer{1, 0, 0}) << "the minimum round-trips";
        expect(loaded.plugin.requirements[0].max_version == skl::amc::SemVer{1, 9, 9}) << "the maximum round-trips";
        expect(loaded.plugin.requirements[0].pinned) << "the pin flag round-trips";
        expect(loaded.plugin.requirements[0].abi_hash == Hash128{0X1111222233334444ULL, 0X5555666677778888ULL})
            << "the pinned hash round-trips";

        ABIModule plain_loaded;
        expect(skl::amc::read_abix(without_path, plain_loaded, error)) << "plain artifact reads back: " << error;
        expect(!plain_loaded.plugin.present) << "an artifact without the section has no policy";

        // A reader must not accept half a plugin section: the tables are only
        // meaningful with their policy header.
        std::filesystem::remove(with_path);
        std::filesystem::remove(without_path);
    }};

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
// AMOD-02: the generated `abix_plugin_query` uses the ABIX C header shape, the
// host's interface identity, and fails closed when the graph cannot be proved.

#include <string>
#include <string_view>

import mcpplibs.mtest;

using mcpplibs::mtest::expect;

import skl.amc.plugin;

import skl.amc.core;

namespace {

using skl::amc::ABIModule;
using skl::amc::Hash128;
using skl::amc::InterfaceRecord;
using skl::amc::MetadataTransport;
using skl::amc::PluginCapability;
using skl::amc::PluginRequirement;
using skl::amc::PluginTier;

constexpr Hash128 renderer_id{0X0123456789ABCDEFULL, 0XFEDCBA9876543210ULL};
constexpr Hash128 overlay_id{0X1111222233334444ULL, 0X5555666677778888ULL};

ABIModule make_module() {
    ABIModule module;
    module.package_name = "better-renderer";
    module.package_version = "1.4.0";
    module.plugin.present = true;
    module.plugin.tier = PluginTier::T3;
    module.plugin.host = "kernel.abix";
    module.plugin.metadata_transport = MetadataTransport::ENCRYPTED;
    module.interfaces.push_back(InterfaceRecord{overlay_id, "IOverlay", 2, 0, 0, 0});
    PluginRequirement requirement;
    requirement.interface_name = "IRenderBackend";
    requirement.min_version = {1, 0, 0};
    requirement.max_version = {1, 9, 9};
    module.plugin.requirements.push_back(requirement);
    PluginCapability capability;
    capability.interface_name = "IOverlay";
    module.plugin.provides.push_back(capability);
    return module;
}

ABIModule make_host(const char *version = "1.5.0", Hash128 overlay = overlay_id) {
    ABIModule host;
    host.package_name = "kernel";
    host.package_version = version;
    host.interfaces.push_back(InterfaceRecord{renderer_id, "IRenderBackend", 1, 0, 0, 0});
    host.interfaces.push_back(InterfaceRecord{overlay, "IOverlay", 2, 0, 0, 0});
    return host;
}

bool contains(std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
}

}   // namespace

mcpplibs::mtest::UTest plugin_manifest_test{
    "plugin_manifest_test", [] {
        const ABIModule module = make_module();
        const ABIModule host = make_host();
        std::string source, error;
        expect(skl::amc::plugin::emit_plugin_manifest(module, &host, source, error))
            << "a proved graph emits a manifest: "
            << error;
        expect(contains(source, "#include \"SKL/ABIX/Plugin/Manifest.h\"")) << "the output uses the ABIX C header";
        expect(contains(source, "#include \"SKL/AMC/Plugin/Extension.h\""))
            << "the output uses the AMC extension record";
        expect(contains(source, "\"better-renderer\"")) << "the manifest carries the module name";
        expect(contains(source, "{1, 4, 0, 0}")) << "the manifest carries the strict semver";
        expect(contains(source, "\"kernel\"")) << "the dependency uses the host package name";
        expect(contains(source, "{1, 0, 0, 0}, {1, 9, 9, 0}")) << "the module version range is emitted";
        expect(contains(source, "0X1111222233334444ULL, 0X5555666677778888ULL"))
            << "the capability uses the host interface id";
        expect(contains(source, "ABIX_DEP_REQUIRED")) << "requirements are mandatory dependencies";
        expect(contains(source, "ABIX_DEFINE_PLUGIN_QUERY(&manifest)")) << "the query symbol is defined";
        expect(contains(source, "ABIX_PLUGIN_MANIFEST_VERSION")) << "the manifest version comes from ABIX";

        // A requirement without max emits ABIX_DEP_ANY_VERSION.
        {
            ABIModule any = make_module();
            any.plugin.requirements[0].any_version = true;
            any.plugin.requirements[0].max_version = {};
            std::string emitted, why;
            expect(skl::amc::plugin::emit_plugin_manifest(any, &host, emitted, why))
                << "an any-version requirement emits: "
                << why;
            expect(contains(emitted, "ABIX_DEP_REQUIRED | ABIX_DEP_ANY_VERSION"))
                << "an omitted max is ABIX_DEP_ANY_VERSION";
        }
        // A host outside the module-version range cannot satisfy the graph.
        {
            const ABIModule old_host = make_host("2.0.0");
            std::string rejected, why;
            expect(!skl::amc::plugin::emit_plugin_manifest(module, &old_host, rejected, why))
                << "a host outside the required module range is rejected";
            expect(contains(why, "module range")) << "the error names the module range";
        }
        // The interface must exist in the host artifact.
        {
            ABIModule incomplete = make_host();
            incomplete.interfaces.erase(incomplete.interfaces.begin());
            std::string rejected, why;
            expect(!skl::amc::plugin::emit_plugin_manifest(module, &incomplete, rejected, why))
                << "a missing host interface is rejected";
            expect(contains(why, "IRenderBackend")) << "the error names the interface";
        }
        // Same name, different contract: the capability keeps the host's id.
        {
            const ABIModule drifted = make_host("1.5.0", Hash128{1, 2});
            std::string rejected, why;
            expect(!skl::amc::plugin::emit_plugin_manifest(module, &drifted, rejected, why))
                << "a capability with the host's name but a different id is rejected";
            expect(contains(why, "different contract")) << "the error explains the drift";
        }
        // Requirements need a host; a leaf module without them does not.
        {
            std::string rejected, why;
            expect(!skl::amc::plugin::emit_plugin_manifest(module, nullptr, rejected, why))
                << "requirements without a host are rejected";
            ABIModule leaf;
            leaf.package_name = "leaf";
            leaf.package_version = "1.0.0";
            leaf.plugin.present = true;
            leaf.plugin.tier = PluginTier::T3;
            leaf.plugin.host = "kernel.abix";
            std::string emitted;
            expect(skl::amc::plugin::emit_plugin_manifest(leaf, nullptr, emitted, why))
                << "a leaf plugin emits without a host: "
                << why;
            expect(contains(emitted, "NULL")) << "an empty dependency or capability table is NULL";
        }
        // No policy, no manifest.
        {
            ABIModule plain;
            plain.package_name = "plain";
            plain.package_version = "1.0.0";
            std::string rejected, why;
            expect(!skl::amc::plugin::emit_plugin_manifest(plain, nullptr, rejected, why))
                << "an artifact without [plugin] emits nothing";
        }
        // T4 pins the build id in the extension record.
        {
            ABIModule t4 = make_module();
            t4.plugin.tier = PluginTier::T4;
            t4.plugin.has_host_build_id = true;
            t4.plugin.host_build_id = Hash128{0X0807060504030201ULL, 0X100F0E0D0C0B0A09ULL};
            std::string emitted, why;
            expect(skl::amc::plugin::emit_plugin_manifest(t4, &host, emitted, why)) << "a t4 manifest emits: " << why;
            expect(contains(emitted, "0X01, 0X02, 0X03, 0X04, 0X05, 0X06, 0X07, 0X08"))
                << "the build id is little-endian lo bytes";
            expect(contains(emitted, "0X09, 0X0A, 0X0B, 0X0C, 0X0D, 0X0E, 0X0F, 0X10"))
                << "the build id is little-endian hi bytes";
            expect(contains(emitted, "    4U,")) << "the extension carries tier 4";
        }
        // F3: a published plugin manifest also embeds its ABIX Metadata Region
        // (and C ABI export table) in the platform metadata section.
        {
            std::string emitted, why;
            expect(skl::amc::plugin::emit_plugin_manifest(module, &host, emitted, why))
                << "the manifest with the metadata region emits: "
                << why;
            expect(contains(emitted, "amc_plugin_metadata_region"))
                << "the emitted source defines the metadata region symbol";
            expect(contains(emitted, "__abix_metadata") && contains(emitted, ".abix.metadata"))
                << "the region is placed in the platform metadata section";
            expect(contains(emitted, "0x41,0x42,0x49,0x58")) << "the Windows PE branch carries the AbixPeHeader prefix";
        }
    }};

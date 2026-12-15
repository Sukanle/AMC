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
// AMOD-01: `[plugin]`, `[[requires]]` and `[[provides]]` are parsed with the
// ABIX 0.7.0 value domain and fail closed. The policy is distribution data:
// it never reaches TypeID, LayoutHash, CALL_ABI or ABIHash.
import mcpplibs.mtest;

using mcpplibs::mtest::expect;

import skl.amc.compilation;

import skl.amc.core;

#include <toml++/toml.h>

#include <string>
#include <string_view>

namespace {

bool parses(std::string_view text, skl::amc::PluginPolicy &policy, std::string &error) {
    const toml::table config = toml::parse(text);
    return skl::amc::compilation::parse_plugin_policy(config, policy, error);
}

bool rejects(std::string_view text) {
    skl::amc::PluginPolicy policy;
    std::string error;
    return !parses(text, policy, error) && !error.empty();
}

constexpr std::string_view valid_t3 = R"toml(
[package]
name = "better-renderer"
version = "1.4.0"

[[interface]]
name = "IOverlay"
methods = ["draw"]

[plugin]
tier = "t3"
host = "../../kernel/kernel.abix"
loader = "vendor-aes"
metadata_transport = "encrypted"
image_layout = "standard"

[[requires]]
interface = "IRenderBackend"
min = "1.0.0"
max = "1.9.9"
abi_hash = "0x0123456789abcdef0123456789abcdef"

[[provides]]
interface = "IOverlay"
)toml";

}   // namespace

mcpplibs::mtest::UTest plugin_config_test{
    "plugin_config_test", [] {
        // A leaf module is legal and carries no policy.
        {
            skl::amc::PluginPolicy policy;
            std::string error;
            expect(parses("[package]\nname = \"leaf\"\nversion = \"1.0\"\n", policy, error))
                << "a module without [plugin] parses: "
                << error;
            expect(!policy.present) << "a module without [plugin] has no manifest";
        }
        // The full t3 shape.
        {
            skl::amc::PluginPolicy policy;
            std::string error;
            expect(parses(valid_t3, policy, error)) << "valid t3 policy parses: " << error;
            expect(policy.present && policy.tier == skl::amc::PluginTier::T3) << "tier is t3";
            expect(policy.host == "../../kernel/kernel.abix") << "host is recorded";
            expect(policy.metadata_transport == skl::amc::MetadataTransport::ENCRYPTED) << "transport is encrypted";
            expect(policy.requirements.size() == 1 && policy.provides.size() == 1)
                << "one requirement and one capability";
            expect(policy.requirements[0].min_version == skl::amc::SemVer{1, 0, 0}) << "min is 1.0.0";
            expect(policy.requirements[0].max_version == skl::amc::SemVer{1, 9, 9}) << "max is 1.9.9";
            expect(policy.requirements[0].pinned) << "abi_hash pins the dependency";
        }
        // t4 is pinned to one host build and cannot adapt a T4 layout.
        {
            skl::amc::PluginPolicy policy;
            std::string error;
            expect(!parses(R"toml(
[package]
name = "mod"
version = "1.0.0"
[plugin]
tier = "t4"
host = "kernel.abix"
)toml",
                policy, error))
                << "t4 without host_build_id is rejected";
            expect(!rejects(R"toml(
[package]
name = "mod"
version = "1.0.0"
[plugin]
tier = "t4"
host = "kernel.abix"
host_build_id = "0x00000000000000000000000000000000"
)toml")) << "t4 with a build id parses";
            expect(rejects(R"toml(
[package]
name = "mod"
version = "1.0.0"
[plugin]
tier = "t4"
host = "kernel.abix"
host_build_id = "0x00000000000000000000000000000000"
[[adapt]]
native = "std::string"
target = "abix_str8"
)toml")) << "t4 with [[adapt]] is rejected";
        }
        // Version domain.
        expect(rejects("[package]\nname = \"m\"\nversion = \"1.4\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"))
            << "a two-part version is rejected once [plugin] is present";
        expect(rejects("[package]\nname = \"m\"\nversion = \"1.4.0-rc1\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"))
            << "pre-release metadata is rejected";
        expect(rejects("[package]\nname = \"m\"\nversion = \"01.4.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"))
            << "leading zeros are rejected";
        expect(rejects("[package]\nname = \"m\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"))
            << "a plugin artifact without a version is rejected";
        // Unknown keys, enum values and structural limits.
        expect(
            rejects("[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"
                    "adapter = true\n"))
            << "unknown [plugin] keys are rejected";
        expect(rejects("[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t2\"\nhost = \"k\"\n"))
            << "an unknown tier is rejected";
        expect(
            rejects("[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"
                    "metadata_transport = \"plain\"\n"))
            << "an unknown transport is rejected";
        expect(
            rejects("[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"
                    "[[requires]]\ninterface = \"I\"\nmin = \"2.0.0\"\nmax = \"1.0.0\"\n"))
            << "min > max is rejected";
        expect(
            rejects("[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"
                    "[[requires]]\ninterface = \"I\"\nabi_hash = \"0x1234\"\n"))
            << "a short abi_hash is rejected";
        expect(
            rejects("[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"
                    "[[requires]]\ninterface = \"I\"\n[[requires]]\ninterface = \"I\"\n"))
            << "duplicate requirements are rejected";
        expect(
            rejects("[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n"
                    "[[provides]]\ninterface = \"I\"\n[[provides]]\ninterface = \"I\"\n"))
            << "duplicate capabilities are rejected";
        {
            std::string text = "[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n";
            for (int i = 0; i < 65; ++i)
                text += "[[requires]]\ninterface = \"I" + std::to_string(i) + "\"\n";
            expect(rejects(text)) << "more than 64 dependencies are rejected";
            text = "[package]\nname = \"m\"\nversion = \"1.0.0\"\n[plugin]\ntier = \"t3\"\nhost = \"k\"\n";
            for (int i = 0; i < 257; ++i)
                text += "[[provides]]\ninterface = \"I" + std::to_string(i) + "\"\n";
            expect(rejects(text)) << "more than 256 capabilities are rejected";
        }
        // Binding: a capability this artifact cannot prove is an error, and a
        // requirement of its own interface is a contradiction.
        {
            skl::amc::PluginPolicy policy;
            std::string error;
            expect(parses(valid_t3, policy, error)) << "policy for binding parses";
            skl::amc::ABIModule module;
            module.interfaces.push_back({
                skl::amc::Hash128{1, 2},
                "IOverlay", 1, 0, 1, 0
            });
            expect(skl::amc::compilation::bind_plugin_interfaces(policy, module, error))
                << "a capability defined by [[interface]] binds: "
                << error;
            skl::amc::ABIModule empty;
            expect(!skl::amc::compilation::bind_plugin_interfaces(policy, empty, error))
                << "an unprovable capability is rejected";
        }
        {
            skl::amc::PluginPolicy policy;
            std::string error;
            expect(parses(R"toml(
[package]
name = "m"
version = "1.0.0"
[[interface]]
name = "IRenderBackend"
methods = ["draw"]
[plugin]
tier = "t3"
host = "kernel.abix"
[[requires]]
interface = "IRenderBackend"
)toml",
                policy, error))
                << "a self-requirement parses structurally";
            skl::amc::ABIModule module;
            module.interfaces.push_back({
                skl::amc::Hash128{1, 2},
                "IRenderBackend", 1, 0, 1, 0
            });
            expect(!skl::amc::compilation::bind_plugin_interfaces(policy, module, error))
                << "requiring an interface this artifact defines is rejected";
        }
    }};

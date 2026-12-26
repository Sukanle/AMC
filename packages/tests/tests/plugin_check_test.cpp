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
// AMOD-04: the build-time plugin graph rules, each failure reported with the
// ABIX `PluginError` name as its diagnostic code.

#include <string>
#include <vector>

import mcpplibs.mtest;

using mcpplibs::mtest::expect;

import skl.amc.plugin;

import skl.amc.core;

namespace {

using skl::amc::ABIModule;
using skl::amc::Hash128;
using skl::amc::InterfaceRecord;
using skl::amc::PluginCapability;
using skl::amc::PluginRequirement;
using skl::amc::PluginTier;

constexpr Hash128 renderer_id{0X0123456789ABCDEFULL, 0XFEDCBA9876543210ULL};
constexpr Hash128 overlay_id{0X1111222233334444ULL, 0X5555666677778888ULL};

ABIModule make_host(const std::string &name = "kernel", const std::string &version = "1.5.0") {
    ABIModule host;
    host.package_name = name;
    host.package_version = version;
    host.interfaces.push_back(InterfaceRecord{renderer_id, "IRenderBackend", 1, 0, 0, 0});
    return host;
}

PluginRequirement renderer_requirement() {
    PluginRequirement requirement;
    requirement.interface_name = "IRenderBackend";
    requirement.min_version = {1, 0, 0};
    requirement.max_version = {1, 9, 9};
    return requirement;
}

ABIModule make_module(const std::string &name = "mod", const std::string &host = "kernel.abix") {
    ABIModule module;
    module.package_name = name;
    module.package_version = "1.4.0";
    module.plugin.present = true;
    module.plugin.tier = PluginTier::T3;
    module.plugin.host = host;
    module.plugin.requirements.push_back(renderer_requirement());
    return module;
}

bool has_code(const skl::amc::diagnostics::DiagnosticList &diagnostics, const std::string &code) {
    for (const auto &diagnostic : diagnostics)
        if (diagnostic.code == code) return true;
    return false;
}

skl::amc::diagnostics::DiagnosticList check(const ABIModule &root,
    const std::vector<skl::amc::plugin::PluginArtifactRef> &candidates,
    const skl::amc::plugin::PluginGraphOptions &options = {}) {
    skl::amc::diagnostics::DiagnosticList diagnostics;
    (void)skl::amc::plugin::check_plugin_graph(root, "mod.abix", candidates, options, diagnostics);
    return diagnostics;
}

}   // namespace

mcpplibs::mtest::UTest plugin_check_test{
    "plugin_check_test", [] {
        ABIModule host = make_host();
        ABIModule module = make_module();
        std::vector<skl::amc::plugin::PluginArtifactRef> candidates{
            {&host, "kernel.abix"}
        };
        skl::amc::plugin::PluginGraphOptions options;
        options.host = &host;

        {
            const auto diagnostics = check(module, candidates, options);
            expect(!skl::amc::diagnostics::has_errors(diagnostics)) << "a provable graph passes";
        }
        {
            ABIModule old = make_host("kernel", "2.0.0");
            options.host = &old;
            const auto diagnostics = check(module,
                {
                    {&old, "kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "version_mismatch")) << "a host outside the range is a version_mismatch";
        }
        {
            ABIModule incomplete = make_host();
            incomplete.interfaces.clear();
            options.host = &incomplete;
            const auto diagnostics = check(module,
                {
                    {&incomplete, "kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "invalid_manifest")) << "a missing required interface is invalid_manifest";
        }
        {
            options.host = nullptr;
            const auto diagnostics = check(module, {}, options);
            expect(has_code(diagnostics, "dependency_missing")) << "an unresolvable host is dependency_missing";
        }
        {
            ABIModule pinned = make_module();
            pinned.plugin.requirements[0].pinned = true;
            pinned.plugin.requirements[0].abi_hash = Hash128{1, 2};
            options.host = &host;
            const auto diagnostics = check(pinned,
                {
                    {&host, "kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "abi_mismatch")) << "a wrong abi_hash pin is abi_mismatch";
        }
        {
            ABIModule t4 = make_module();
            t4.plugin.tier = PluginTier::T4;
            t4.plugin.has_host_build_id = true;
            t4.plugin.host_build_id = Hash128{1, 2};
            options.host = &host;
            options.has_build_id = true;
            options.build_id = Hash128{3, 4};
            const auto diagnostics = check(t4,
                {
                    {&host, "kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "tier_mismatch")) << "a t4 build-id mismatch is tier_mismatch";
            options.has_build_id = false;
        }
        {
            // Two artifacts answer to the same dependency name.
            ABIModule host_a = make_host();
            ABIModule host_b = make_host();
            options.host = nullptr;
            const auto diagnostics = check(module,
                {
                    {&host_a, "a/kernel.abix"},
                    {&host_b, "b/kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "duplicate_module")) << "two artifacts for one name are duplicate_module";
        }
        {
            ABIModule host_a = make_host("kernel", "1.5.0");
            ABIModule host_b = make_host("kernel", "1.6.0");
            options.host = nullptr;
            const auto diagnostics = check(module,
                {
                    {&host_a, "a/kernel.abix"},
                    {&host_b, "b/kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "dependency_conflict"))
                << "two module versions for one name are dependency_conflict";
        }
        {
            // a -> b -> a is a cycle even though the second `a` is another file.
            ABIModule a = make_module("a", "b.abix");
            ABIModule b = make_module("b", "a.abix");
            b.interfaces.push_back(InterfaceRecord{renderer_id, "IRenderBackend", 1, 0, 0, 0});
            ABIModule a_again = make_module("a", "b.abix");
            a_again.interfaces.push_back(InterfaceRecord{renderer_id, "IRenderBackend", 1, 0, 0, 0});
            const auto diagnostics = check(a,
                {
                    {      &b, "b.abix"},
                    {&a_again, "a.abix"}
            },
                {});
            expect(has_code(diagnostics, "dependency_cycle")) << "a -> b -> a is dependency_cycle";
        }
        {
            ABIModule many = make_module();
            for (int i = 0; i < 65; ++i) {
                PluginRequirement requirement = renderer_requirement();
                requirement.interface_name = "I" + std::to_string(i);
                many.plugin.requirements.push_back(requirement);
            }
            options.host = &host;
            const auto diagnostics = check(many,
                {
                    {&host, "kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "capacity_exceeded")) << "more than 64 dependencies is capacity_exceeded";
        }
        {
            ABIModule leaf;
            leaf.package_name = "leaf";
            leaf.package_version = "1.0.0";
            const auto diagnostics = check(leaf, {}, {});
            expect(has_code(diagnostics, "manifest_missing")) << "a leaf root has no manifest";
        }
        {
            ABIModule bad = make_module();
            PluginCapability capability;
            capability.interface_name = "IOverlay";
            bad.plugin.provides.push_back(capability);
            options.host = &host;
            const auto diagnostics = check(bad,
                {
                    {&host, "kernel.abix"}
            },
                options);
            expect(has_code(diagnostics, "invalid_manifest")) << "an unprovable capability is invalid_manifest";
        }
    }};

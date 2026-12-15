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
// AMOD-08: the C ABI is usable from a consumer that never imports an AMC C++
// module. This test only includes the C header.
import mcpplibs.mtest;

using mcpplibs::mtest::expect;

import skl.amc.core;

#include "SKL/AMC/Plugin/CAPI.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using skl::amc::ABIModule;
using skl::amc::Hash128;
using skl::amc::PluginTier;

std::string temp_path(const char *name) {
    return (std::filesystem::temp_directory_path() / (std::string("amc_capi_") + name)).string();
}

ABIModule make_module(bool plugin) {
    ABIModule module;
    module.package_name = "mod";
    module.package_version = "1.4.0";
    module.arch = 1;
    module.os = 1;
    module.target_abi = 1;
    module.pointer_bits = 64;
    module.layout_encoding_version = skl::amc::canonical_layout_version;
    if (plugin) {
        module.plugin.present = true;
        module.plugin.tier = PluginTier::T3;
        module.plugin.host = "kernel.abix";
        module.plugin.loader = "vendor-aes";
    }
    return module;
}

}   // namespace

mcpplibs::mtest::UTest plugin_capi_test{
    "plugin_capi_test", [] {
        amc_module *missing = nullptr;
        expect(amc_module_open("/nonexistent/never.abix", nullptr, &missing) == AMC_STATUS_INVALID_ARTIFACT)
            << "a missing artifact is reported through the C status";
        expect(missing == nullptr) << "a failed open leaves the handle null";

        const std::string host_path = temp_path("kernel.abix");
        const std::string mod_path = temp_path("mod.abix");
        ABIModule host_module = make_module(false);
        host_module.package_name = "kernel";
        host_module.package_version = "1.5.0";
        ABIModule mod_module = make_module(true);
        std::string error;
        expect(skl::amc::write_abix(host_module, host_path, error)) << "host writes: " << error;
        expect(skl::amc::write_abix(mod_module, mod_path, error)) << "module writes: " << error;

        amc_module *host = nullptr;
        amc_module *mod = nullptr;
        expect(amc_module_open(host_path.c_str(), nullptr, &host) == AMC_STATUS_OK) << "host opens";
        expect(amc_module_open(mod_path.c_str(), nullptr, &mod) == AMC_STATUS_OK) << "module opens";
        expect(host != nullptr && mod != nullptr) << "handles are opaque and non-null";

        uint8_t hash[16] = {};
        expect(amc_module_abi_hash(mod, hash) == AMC_STATUS_OK) << "abi_hash is available";
        const Hash128 expected = skl::amc::abi_hash(mod_module);
        expect(std::memcmp(hash, &expected.lo, 8) == 0 && std::memcmp(hash + 8, &expected.hi, 8) == 0)
            << "the C hash uses Hash128{lo, hi} order";
        uint8_t build_id[16] = {};
        expect(amc_module_build_id(mod, build_id) == AMC_STATUS_OK) << "build id is available";
        expect(amc_module_build_id(host, build_id) == AMC_STATUS_OK) << "host build id is available";

        amc_plugin_view view{};
        expect(amc_module_plugin(mod, &view) == AMC_STATUS_OK) << "the plugin view is available";
        expect(std::string(view.name) == "mod") << "the view carries the name";
        expect(view.tier == AMC_PLUGIN_TIER_T3) << "the view carries the tier";
        expect(std::string(view.host) == "kernel.abix") << "the view carries the host";
        amc_plugin_view leaf{};
        expect(amc_module_plugin(host, &leaf) == AMC_STATUS_MANIFEST_MISSING) << "a leaf module has no manifest";

        amc_check_report report{};
        expect(amc_plugin_check(host, mod, nullptr, &report) == AMC_STATUS_OK)
            << "the graph check passes: "
            << report.message;
        expect(report.abi_version == AMC_PLUGIN_API_VERSION) << "the report carries its ABI version";

        amc_check_options options{};
        options.abi_version = AMC_PLUGIN_API_VERSION;
        options.struct_size = sizeof(options);
        options.has_build_id = 1;
        options.build_id.lo = 1;
        // A t3 module does not pin its build id, so the option is ignored.
        expect(amc_plugin_check(host, mod, &options, &report) == AMC_STATUS_OK)
            << "a t3 module ignores the t4 build id";

        amc_module_close(mod);
        amc_module_close(host);
        std::filesystem::remove(host_path);
        std::filesystem::remove(mod_path);
    }};

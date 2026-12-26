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
// AMOD-05: `[[implements]].interface_ref` imports the host's interface
// contract, so the capability and the binding carry the host's identity.

#include <toml++/toml.h>
#include <cstdio>
#include <filesystem>
#include <string>

import mcpplibs.mtest;

using mcpplibs::mtest::expect;

import skl.amc.compilation;

import skl.amc.core;

namespace {

using skl::amc::ABIModule;
using skl::amc::Function;
using skl::amc::Hash128;
using skl::amc::InterfaceMethod;
using skl::amc::InterfaceRecord;
using skl::amc::Parameter;
using skl::amc::Type;

skl::amc::Hash128 primitive_id(std::string_view key) {
    return skl::amc::hash_text(std::string("prim:") + std::string(key), 0X54595045);
}

Type make_i32() {
    Type type;
    type.name = "int32_t";
    type.kind = skl::amc::TypeKind::PRIMITIVE;
    type.id = primitive_id("i32");
    type.primitive_abi =
        skl::amc::primitive_abi(4, skl::amc::PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
    type.size = 4;
    type.align = 4;
    return type;
}

Function make_function(const std::string &name, Hash128 parameter_type) {
    Function function;
    function.name = name;
    function.return_type = parameter_type;
    Parameter parameter;
    parameter.type_id = parameter_type;
    function.params.push_back(parameter);
    function.signature = skl::amc::signature_hash(function);
    return function;
}

ABIModule make_host() {
    ABIModule host;
    host.package_name = "kernel";
    host.package_version = "1.5.0";
    host.arch = 1;
    host.os = 1;
    host.target_abi = 1;
    host.pointer_bits = 64;
    host.layout_encoding_version = skl::amc::canonical_layout_version;
    const Type i32 = make_i32();
    host.types.push_back(i32);
    const Function render = make_function("kernel_render", i32.id);
    host.functions.push_back(render);

    InterfaceMethod method;
    method.name = render.name;
    method.return_type = render.return_type;
    method.parameters = render.params;
    method.slot = 0;
    method.signature = skl::amc::method_signature_hash(method);
    host.interface_methods.push_back(method);
    InterfaceRecord record;
    record.name = "IRenderBackend";
    record.version = 1;
    record.method_begin = 0;
    record.method_count = 1;
    record.id = skl::amc::interface_hash(record, host.interface_methods);
    host.interface_methods[0].interface_id = record.id;
    host.interfaces.push_back(record);
    return host;
}

std::string temp_path(const char *name) {
    return (std::filesystem::temp_directory_path() / (std::string("amc_interface_ref_") + name)).string();
}

std::string config_text(
    const std::string &host_path, const std::string &method = "my_render", const std::string &parameter = "int32_t") {
    return std::string("[package]\nname = \"mod\"\nversion = \"1.0.0\"\n")
         + "[[expose]]\nlanguage = \"cpp\"\nfiles = []\n"
         + "[[implements]]\ninterface_ref = \""
         + host_path
         + "#IRenderBackend\"\n"
         + "type = \""
         + parameter
         + "\"\nmethods = [\""
         + method
         + "\"]\n";
}

}   // namespace

mcpplibs::mtest::UTest interface_ref_test{
    "interface_ref_test", [] {
        const std::string host_path = temp_path("kernel.abix");
        ABIModule host = make_host();
        std::string error;
        expect(skl::amc::write_abix(host, host_path, error)) << "host artifact writes: " << error;
        const std::string host_ref = std::filesystem::path(host_path).filename().string();

        const Type i32 = make_i32();
        {
            ABIModule module;
            module.package_name = "mod";
            module.package_version = "1.0.0";
            module.types.push_back(i32);
            const Function adapter = make_function("my_render", i32.id);
            module.functions.push_back(adapter);
            const toml::table config = toml::parse(config_text(host_ref));
            expect(skl::amc::compilation::resolve_interfaces(
                config, module, std::filesystem::temp_directory_path(), error))
                << "interface_ref resolves: "
                << error;
            expect(module.interfaces.size() == 1) << "the host interface is imported";
            expect(module.interfaces[0].id == host.interfaces[0].id)
                << "the imported identity is the host's, not a local recomputation";
            expect(module.implementations.size() == 1) << "the implementation is recorded";
            expect(module.implementations[0].interface_id == host.interfaces[0].id)
                << "the implementation binds the host interface id";
            expect(module.method_bindings.size() == 1) << "the method is bound";
            expect(module.method_bindings[0].method_signature == host.interface_methods[0].signature)
                << "the binding uses the host method signature";
        }
        {
            // A different parameter type is signature drift, not an adapter.
            ABIModule module;
            module.package_name = "mod";
            module.package_version = "1.0.0";
            module.types.push_back(i32);
            Type i64 = i32;
            i64.name = "int64_t";
            i64.id = primitive_id("i64");
            i64.primitive_abi =
                skl::amc::primitive_abi(8, skl::amc::PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
            i64.size = 8;
            module.types.push_back(i64);
            module.functions.push_back(make_function("my_render", i64.id));
            const toml::table config = toml::parse(config_text(host_ref, "my_render", "int64_t"));
            expect(!skl::amc::compilation::resolve_interfaces(
                config, module, std::filesystem::temp_directory_path(), error))
                << "a different call shape is rejected";
            expect(error.find("does not match host interface method") != std::string::npos)
                << "the error names the drift";
        }
        {
            // A ref to a missing interface is reported, never guessed.
            ABIModule module;
            module.package_name = "mod";
            module.package_version = "1.0.0";
            module.types.push_back(i32);
            module.functions.push_back(make_function("my_render", i32.id));
            std::string text = config_text(host_ref);
            text.replace(text.find("IRenderBackend"), std::string("IRenderBackend").size(), "INope");
            const toml::table config = toml::parse(text);
            expect(!skl::amc::compilation::resolve_interfaces(
                config, module, std::filesystem::temp_directory_path(), error))
                << "a missing host interface is rejected";
        }
        std::filesystem::remove(host_path);
    }};

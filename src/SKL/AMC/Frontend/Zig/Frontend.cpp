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
import skl.amc.frontend;

import skl.amc.lang;

import skl.amc.core;

#include <string_view>
#include <utility>
#include <cstdint>

#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>

#include <format>
#include <print>

#include <memory>
#include <string>
#include <vector>

namespace skl::amc::lang::zig {
namespace {

void print_errors(const std::vector<ParseError> &errors) {
    for (const auto &error : errors) {
        if (!error.location.file.empty())
            std::print(stderr, "{}:{}:{}: {}\n", error.location.file, error.location.line, error.location.column,
                error.message);
        else
            std::print(stderr, "{}\n", error.message);
    }
}

bool target_from_config(const amc::lang::Config &config, ZigTargetFacts &target, std::string &error) {
    amc::lang::TargetSpec spec = config.target;
    amc::lang::TargetFacts facts;
    if (!amc::lang::resolve_target_spec(spec, facts, error)) return false;
    if (facts.endianness == amc::lang::Endianness::Unknown) {
        error = "target triple does not specify endianness";
        return false;
    }
    if (facts.arch == amc::lang::TargetArch::Unspecified || facts.os == amc::lang::TargetOs::Unspecified) {
        error = "target architecture or OS is not encodable in ABIX";
        return false;
    }
    target.arch = static_cast<uint32_t>(facts.arch);
    target.os = static_cast<uint32_t>(facts.os);
    target.target_abi = static_cast<uint32_t>(facts.target_abi);
    target.pointer_bits = static_cast<uint32_t>(facts.pointer_bits);
    target.c_long_bits = static_cast<uint32_t>(facts.c_long_bits);
    target.little_endian = facts.endianness == amc::lang::Endianness::Little;
    return true;
}

// Resolve `config.files` relative to the configuration directory. Zig import
// paths are file names, not a package manager resolution model.
std::string resolve_file(const std::string &base, const std::string &file) {
    if (file.empty()) return {};
    std::string_view ref(file);
    if (llvm::sys::path::is_absolute(ref)) return file;
    return (base.empty() ? std::string{} : base + "/") + file;
}

}   // namespace

int run_frontend(const char *config_path, const char *output_path) {
    amc::lang::Config config;
    std::string error;
    if (!amc::lang::config_load(config_path, "zig", config, error)) {
        std::print(stderr, "{}\n", error);
        return 1;
    }
    ZigTargetFacts target;
    if (!target_from_config(config, target, error)) {
        std::print(stderr, "{}\n", error);
        return 1;
    }

    const std::string base = llvm::sys::path::parent_path(config_path).str();
    std::vector<std::unique_ptr<llvm::MemoryBuffer>> buffers;
    SourceModule source;
    for (const std::string &file : config.files) {
        const std::string path = resolve_file(base, file);
        auto buffer = llvm::MemoryBuffer::getFile(path);
        if (!buffer) {
            std::print(stderr, "cannot read {}: {}\n", path, buffer.getError().message());
            return 1;
        }
        buffers.push_back(std::move(*buffer));
        SourceModule parsed = parse_source(buffers.back()->getBuffer(), file);
        for (auto &declaration : parsed.declarations)
            source.declarations.push_back(std::move(declaration));
        for (auto &diagnostic : parsed.errors)
            source.errors.push_back(std::move(diagnostic));
        for (auto &entry : parsed.non_abi_types)
            source.non_abi_types.emplace(entry.first, std::move(entry.second));
        for (auto &entry : parsed.non_abi_symbols)
            source.non_abi_symbols.emplace(entry.first, std::move(entry.second));
    }
    if (source.declarations.empty() && source.errors.empty()) {
        std::print(stderr, "no Zig declarations found in: {}\n", config_path);
        return 1;
    }
    if (!source.errors.empty()) {
        print_errors(source.errors);
        return 1;
    }

    // `symbols` is a contract. If it names a declaration the parser skipped as
    // non-ABI, report why instead of the later generic "symbol not found".
    const auto declared = [&](const std::string &name) {
        for (const auto &declaration : source.declarations)
            if (declaration.name == name) return true;
        return false;
    };
    for (const std::string &symbol : config.symbols) {
        if (declared(symbol)) continue;
        const auto type = source.non_abi_types.find(symbol);
        if (type != source.non_abi_types.end()) {
            print_errors({
                ParseError{type->second.reason, type->second.location}
            });
            return 1;
        }
        const auto function = source.non_abi_symbols.find(symbol);
        if (function != source.non_abi_symbols.end()) {
            print_errors({
                ParseError{function->second.reason, function->second.location}
            });
            return 1;
        }
    }

    const ZigLayoutResult layout = compute_layout(source, target);
    if (!layout.ok()) {
        print_errors(layout.errors);
        return 1;
    }
    std::vector<ZigExposedFunction> exposed;
    exposed.reserve(config.zig_exposed.size());
    for (const auto &declaration : config.zig_exposed) {
        ZigExposedFunction function;
        function.name = declaration.function;
        function.symbol = declaration.symbol;
        function.return_type = declaration.returns;
        function.parameter_types = declaration.params;
        exposed.push_back(std::move(function));
    }

    ZigBuildResult built = build_module(source, layout, target, "zig", "1.0", exposed);
    if (!built.ok()) {
        print_errors(built.errors);
        return 1;
    }
    built.module.validation = static_cast<uint32_t>(config.validation);
    amc::ir::recompute_call_abi(built.module);
    if (!amc::write_abix(built.module, output_path, error)) {
        std::print(stderr, "{}\n", error);
        return 1;
    }
    return 0;
}

}   // namespace skl::amc::lang::zig

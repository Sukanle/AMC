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
#include "SKL/AMC/CLI/Support.h"
#include "SKL/AMC/Artifact/Metadata.h"
#include "SKL/AMC/Backend/Lua/Lua.h"
#include "SKL/AMC/Compilation/Config.h"
#include "SKL/AMC/Compilation/Provider.h"
#include "SKL/AMC/Core/Adapter.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Diagnostics/Error.h"
#include "SKL/AMC/IR/CallAbi.h"
#include "SKL/AMC/Support/CommandLine.h"
#include "SKL/AMC/Private/Support/File.h"
#include "SKL/AMC/Support/Language.h"
#include "SKL/AMC/Util/Error.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <llvm/Support/CommandLine.h>

#include <fmt/format.h>

namespace fs = std::filesystem;
using skl::amc::support::Language;
using skl::amc::util::fail;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

llvm::cl::SubCommand generate_subcommand("generate", "Project an artifact to a language backend");
llvm::cl::SubCommand backend_subcommand("backend", "Run a language backend directly");
llvm::cl::SubCommandGroup generate_group{&generate_subcommand, &backend_subcommand};
llvm::cl::opt<std::string> generate_input(llvm::cl::Positional, llvm::cl::desc("<file.abix>"), llvm::cl::Required,
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));
llvm::cl::opt<std::string> generate_language("l", llvm::cl::desc("Projection language"),
    llvm::cl::value_desc("cpp|lua|rust|zig"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));
llvm::cl::opt<std::string> generate_output("o", llvm::cl::desc("Output directory or file"),
    llvm::cl::value_desc("path"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));
llvm::cl::opt<bool> generate_rust_shared_metadata("rust-shared-metadata",
    llvm::cl::desc("Use the separate `skl-abix-metadata` crate instead of embedding the ABIX metadata parser"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));
llvm::cl::opt<bool> generate_rust_embedded_metadata("rust-embedded-metadata",
    llvm::cl::desc("Embed the ABIX metadata parser in the Rust projection (the standalone default)"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));
llvm::cl::opt<bool> generate_rust_module("rust-module",
    llvm::cl::desc("Emit a module-safe Rust projection (no crate-level inner attributes) for build.rs / OUT_DIR"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));
llvm::cl::opt<bool> generate_rust_no_metadata("rust-no-metadata",
    llvm::cl::desc("Omit the embedded ABIX Metadata Region and its reader (minimal binding file)"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));
llvm::cl::opt<bool> generate_lua_ffi("lua-ffi",
    llvm::cl::desc("Emit a LuaJIT FFI binding module (ffi.cdef + loader) instead of the Aue contract"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(generate_group));

llvm::cl::SubCommand frontend_subcommand("frontend", "Run one language frontend");
llvm::cl::opt<std::string> frontend_language("l", llvm::cl::desc("Source language"),
    llvm::cl::value_desc("cpp|rust|zig"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(frontend_subcommand));
llvm::cl::opt<std::string> frontend_config("c", llvm::cl::desc("Frontend configuration"),
    llvm::cl::value_desc("file.abic.toml"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(frontend_subcommand));
llvm::cl::opt<std::string> frontend_output("o", llvm::cl::desc("Output .abix artifact"),
    llvm::cl::value_desc("file.abix"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(frontend_subcommand));

using GenerateHandler = int (*)(const fs::path &, const fs::path &, const fs::path &, bool);

int generate_lua(const fs::path &, const fs::path &input, const fs::path &output, bool backend) {
    if (backend) return usage_error("backend is a C++ provider capability; use generate for lua");
    amc::ABIModule module;
    std::string error;
    if (!amc::load_module_source(input.string(), module, error))
        return fail(read_error_category(error), "read_abix", error, input.string());
    // `--lua-ffi` selects the LuaJIT binding module; otherwise the output
    // extension keeps the historical split: `.lua` is the Aue conformance
    // script, anything else is the `lua_State` contract header.
    const bool ffi_binding = generate_lua_ffi;
    const bool conformance = !ffi_binding && output.extension() == ".lua";
    const std::string text = ffi_binding ? amc::generate_lua_ffi(module, error)
                           : conformance ? amc::generate_lua_conformance(module, error)
                                         : amc::generate_lua_contract(module, error);
    if (!error.empty()) return fail(amc::ErrorCategory::INTERNAL, "generate_lua", error, input.string());
    fs::path destination = output;
    if (destination.extension() != ".hpp" && destination.extension() != ".lua")
        destination /= ffi_binding ? "amc_lua_ffi.lua" : "amc_lua_contract.hpp";
    if (!destination.parent_path().empty()) {
        if (auto err = amc::support::make_directories(destination.parent_path().string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create output directory", destination.string(),
                amc::support::error_message(std::move(err)));
    }
    if (auto err = amc::support::write_text_file(destination.string(), text))
        return fail(amc::ErrorCategory::IO, "generate", "cannot write output", destination.string(),
            amc::support::error_message(std::move(err)));
    return 0;
}

int generate_provider(
    Language language, const fs::path &base_provider, const fs::path &input, const fs::path &output, bool backend) {
    const fs::path provider =
        amc::compilation::provider_executable(base_provider, amc::support::language_name(language));
    if (backend) {
        std::string error;
        if (!amc::compilation::dispatch_provider(provider, amc::support::Capability::BACKEND, input, output, error))
            return fail(amc::ErrorCategory::PROVIDER, "backend", error, input.string());
        return 0;
    }
    const char *extension = language == Language::CPP ? ".hpp" : (language == Language::RUST ? ".rs" : ".zig");
    return amc::compilation::generate(provider, input, output, extension);
}

int generate_cpp(const fs::path &provider, const fs::path &input, const fs::path &output, bool backend) {
    return generate_provider(Language::CPP, provider, input, output, backend);
}

int generate_rust(const fs::path &provider, const fs::path &input, const fs::path &output, bool backend) {
    // The standalone parser is the default: the shared crate is a local,
    // unpublished experiment, so a copied projection must not depend on it.
    // `--rust-shared-metadata` opts into the crate; `--rust-embedded-metadata`
    // remains accepted as an explicit spelling of the default.
    if (generate_rust_no_metadata) {
#if defined(_WIN32)
        _putenv_s("AMC_RUST_NO_METADATA", "1");
        _putenv_s("AMC_RUST_EMBEDDED_METADATA", "");
        _putenv_s("AMC_RUST_SHARED_METADATA", "");
#else
        setenv("AMC_RUST_NO_METADATA", "1", 1);
        unsetenv("AMC_RUST_EMBEDDED_METADATA");
        unsetenv("AMC_RUST_SHARED_METADATA");
#endif
    } else {
        if (generate_rust_embedded_metadata) {
#if defined(_WIN32)
            _putenv_s("AMC_RUST_EMBEDDED_METADATA", "1");
#else
            setenv("AMC_RUST_EMBEDDED_METADATA", "1", 1);
#endif
        }
        if (generate_rust_shared_metadata) {
#if defined(_WIN32)
            _putenv_s("AMC_RUST_EMBEDDED_METADATA", "");
            _putenv_s("AMC_RUST_SHARED_METADATA", "1");
#else
            unsetenv("AMC_RUST_EMBEDDED_METADATA");
            setenv("AMC_RUST_SHARED_METADATA", "1", 1);
#endif
        }
    }
    if (generate_rust_module) {
#if defined(_WIN32)
        _putenv_s("AMC_RUST_MODULE", "1");
#else
        setenv("AMC_RUST_MODULE", "1", 1);
#endif
    }
    return generate_provider(Language::RUST, provider, input, output, backend);
}

int generate_zig(const fs::path &provider, const fs::path &input, const fs::path &output, bool backend) {
    return generate_provider(Language::ZIG, provider, input, output, backend);
}

struct LanguageHandler {
    Language language;
    GenerateHandler run;
};

const LanguageHandler kLanguageHandlers[] = {
    { Language::LUA,  generate_lua},
    { Language::CPP,  generate_cpp},
    {Language::RUST, generate_rust},
    { Language::ZIG,  generate_zig},
};

}   // namespace

int cmd_generate(bool backend, const fs::path &provider) {
    const fs::path input = generate_input.getValue();
    const fs::path output = generate_output.getValue();
    if (generate_language.empty() || output.empty())
        return usage_error("generate expects -l cpp|lua|rust|zig -o <directory|file>");

    const Language language = support::language_from(generate_language);
    for (const LanguageHandler &handler : kLanguageHandlers)
        if (handler.language == language) return handler.run(provider, input, output, backend);
    return usage_error("generate expects -l cpp|lua|rust|zig -o <directory|file>");
}

int cmd_frontend(const fs::path &provider) {
    const std::string &language = frontend_language;
    const fs::path config_path = frontend_config.getValue();
    const fs::path output_path = frontend_output.getValue();
    const Language language_kind = support::language_from(language);
    if (language.empty()
        || language_kind == Language::UNKNOWN
        || language_kind == Language::LUA
        || config_path.empty()
        || output_path.empty())
        return usage_error("frontend expects -l cpp|rust|zig -c <config> -o <output>");

    std::string error;
    const fs::path selected = amc::compilation::provider_executable(provider, language);
    if (!amc::compilation::dispatch_provider(
            selected, amc::support::Capability::FRONTEND, config_path, output_path, error))
        return fail(amc::ErrorCategory::PROVIDER, "frontend", error, config_path.string());
    try {
        const toml::table config = toml::parse_file(config_path.string());
        amc::ABIModule module;
        if (!amc::read_abix(output_path.string(), module, error))
            return fail(read_error_category(error), "read_abix", error, output_path.string());
        amc::compilation::apply_target_and_layout(config, module);
        amc::ir::recompute_call_abi(module);
        if (!amc::write_abix(module, output_path.string(), error))
            return fail(amc::ErrorCategory::IO, "write_abix", error, output_path.string());
    } catch (const toml::parse_error &e) {
        return fail(amc::ErrorCategory::CONFIG, "frontend", std::string(e.description()), config_path.string());
    }
    return 0;
}

namespace {
const bool generate_registered = amc::support::register_command_handler(amc::support::Command::GENERATE,
    [](const fs::path &executable_dir) { return cmd_generate(false, executable_dir / "amc-cpp"); });
const bool backend_registered = amc::support::register_command_handler(amc::support::Command::BACKEND,
    [](const fs::path &executable_dir) { return cmd_generate(true, executable_dir / "amc-cpp"); });
const bool frontend_registered = amc::support::register_command_handler(amc::support::Command::FRONTEND,
    [](const fs::path &executable_dir) { return cmd_frontend(executable_dir / "amc-cpp"); });
}   // namespace

}   // namespace skl::amc::cli

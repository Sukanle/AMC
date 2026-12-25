module;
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

#include <utility>
#include <cstdint>
#include "SKL/AMC/Private/Support/File.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <charconv>
#include <format>
#include <print>

#include <stdint.h>
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include <string_view>
#include <toml++/toml.h>

module skl.amc.cli;
import :private_commandline;
import skl.amc.compilation;
import skl.amc.backend;
import skl.amc.lang;
import skl.amc.artifact;
import skl.amc.core;

namespace fs = std::filesystem;
using skl::amc::support::Language;
using skl::amc::util::fail;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

std::string generate_input;
std::string generate_language;
std::string generate_output;
std::string generate_config;
std::string generate_provider_mode = "full";
bool generate_rust_shared_metadata;
bool generate_rust_embedded_metadata;
bool generate_rust_module;
bool generate_rust_no_metadata;
bool generate_lua_ffi;
std::vector<std::string> generate_wasm_guest;
std::string generate_wasm_runtime = "user";
bool generate_wasm_contract_only;
bool generate_wasm_no_bridge;
bool generate_wasm_strict = true;
bool generate_wasm_no_strict;
std::string generate_wasm_profile = "";
std::vector<std::string> generate_wasm_capability;
std::vector<std::string> generate_wasm_feature;

std::string frontend_language;
std::string frontend_config;
std::string frontend_output;

void apply(const cmd::ParsedArgs &args) {
    generate_input = positional(args, 0);
    generate_language = value(args, "language");
    generate_output = value(args, "output");
    generate_config = value(args, "config");
    generate_provider_mode = value(args, "provider", "full");
    generate_rust_shared_metadata = flag(args, "rust-shared-metadata");
    generate_rust_embedded_metadata = flag(args, "rust-embedded-metadata");
    generate_rust_module = flag(args, "rust-module");
    generate_rust_no_metadata = flag(args, "rust-no-metadata");
    generate_lua_ffi = flag(args, "lua-ffi");
    generate_wasm_guest = values(args, "wasm-guest");
    generate_wasm_runtime = value(args, "wasm-runtime", "user");
    generate_wasm_contract_only = flag(args, "wasm-contract-only");
    generate_wasm_no_bridge = flag(args, "wasm-no-bridge");
    generate_wasm_no_strict = flag(args, "wasm-no-strict");
    generate_wasm_profile = value(args, "wasm-profile", "");
    generate_wasm_capability = values(args, "wasm-capability");
    generate_wasm_feature = values(args, "wasm-feature");
    frontend_language = value(args, "language");
    frontend_config = value(args, "config");
    frontend_output = value(args, "output");
}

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

std::string wasm_diagnostics_text(const amc::diagnostics::DiagnosticList &diagnostics) {
    std::string output;
    for (const auto &diagnostic : diagnostics) {
        if (!diagnostic.file.empty()) {
            output += diagnostic.file;
            if (diagnostic.line != 0) {
                output += std::format(":{}", diagnostic.line);
                if (diagnostic.column != 0) output += std::format(":{}", diagnostic.column);
            }
            output += ": ";
        } else {
            output += "backend: ";
        }
        output += amc::diagnostics::severity_name(diagnostic.severity);
        output += ": ";
        if (!diagnostic.code.empty()) {
            output += diagnostic.code;
            output += ": ";
        }
        output += diagnostic.message;
        output += '\n';
    }
    return output;
}

int generate_wasm(const fs::path &, const fs::path &input, const fs::path &output, bool backend) {
    if (backend) return usage_error("wasm is a built-in backend; use generate -l wasm");
    amc::ABIModule module;
    std::string error;
    if (!amc::load_module_source(input.string(), module, error))
        return fail(read_error_category(error), "read_abix", error, input.string());

    amc::lang::wasm::WasmOptions options;
    options.strict = generate_wasm_strict && !generate_wasm_no_strict;
    options.contract_only = generate_wasm_contract_only;
    options.emit_bridge = !generate_wasm_no_bridge;
    if (!generate_wasm_guest.empty()) options.guests.assign(generate_wasm_guest.begin(), generate_wasm_guest.end());
    options.runtime = generate_wasm_runtime;
    options.capabilities.assign(generate_wasm_capability.begin(), generate_wasm_capability.end());
    if (!generate_wasm_feature.empty())
        options.features.assign(generate_wasm_feature.begin(), generate_wasm_feature.end());
    if (options.runtime != "user" && options.runtime != "wamr")
        return usage_error("--wasm-runtime accepts only user or wamr");
    if (!generate_wasm_profile.empty()) {
        uint32_t profile = 0;
        const char *begin = generate_wasm_profile.data();
        const char *end = begin + generate_wasm_profile.size();
        const auto parsed = std::from_chars(begin, end, profile);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            return usage_error("--wasm-profile expects a packed decimal version such as 100000");
        options.profile_version = profile;
    }

    // The `.abix.meta` sidecar is optional provenance. A malformed sidecar is a
    // warning, not a generation failure: the contract only needs host_abi_id.
    amc::Hash128 meta_abi{}, meta_image{};
    std::string meta_error;
    if (amc::compilation::read_abix_meta_identity(input, meta_abi, meta_image, meta_error))
        options.host_image_id = meta_image;
    else if (!meta_error.empty())
        std::print(stderr, "wasm: ignoring {}: {}\n", input.string() + ".meta", meta_error);

    amc::lang::wasm::WasmOutput wasm_output;
    amc::diagnostics::DiagnosticList diagnostics;
    if (!amc::lang::wasm::generate_wasm(module, options, wasm_output, diagnostics, error)) {
        if (!diagnostics.empty()) std::print(stderr, "{}", wasm_diagnostics_text(diagnostics));
        return fail(amc::ErrorCategory::VALIDATION, "generate_wasm", error, input.string());
    }
    if (!diagnostics.empty()) std::print(stderr, "{}", wasm_diagnostics_text(diagnostics));

    fs::path destination = output;
    fs::path output_dir;
    if (destination.extension() == ".json") {
        output_dir = destination.parent_path();
        if (output_dir.empty()) output_dir = ".";
    } else {
        output_dir = destination;
        destination /= input.stem().string() + ".wasmcontract.json";
    }
    if (!destination.parent_path().empty()) {
        if (auto err = amc::support::make_directories(destination.parent_path().string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create output directory", destination.string(),
                amc::support::error_message(std::move(err)));
    }
    if (auto err = amc::support::write_text_file(destination.string(), wasm_output.contract_json))
        return fail(amc::ErrorCategory::IO, "generate", "cannot write output", destination.string(),
            amc::support::error_message(std::move(err)));

    if (!wasm_output.guest_rust.empty()) {
        const fs::path guest_dir = output_dir / "guest" / "rust";
        if (auto err = amc::support::make_directories(guest_dir.string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create guest directory", guest_dir.string(),
                amc::support::error_message(std::move(err)));
        if (auto err = amc::support::write_text_file((guest_dir / "amc_wasm.rs").string(), wasm_output.guest_rust))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write guest SDK",
                (guest_dir / "amc_wasm.rs").string(), amc::support::error_message(std::move(err)));
        if (auto err = amc::support::write_text_file((guest_dir / "Cargo.toml").string(), wasm_output.guest_cargo))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write guest manifest",
                (guest_dir / "Cargo.toml").string(), amc::support::error_message(std::move(err)));
    }

    if (!wasm_output.guest_c_header.empty()) {
        const fs::path guest_dir = output_dir / "guest" / "c";
        if (auto err = amc::support::make_directories(guest_dir.string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create guest directory", guest_dir.string(),
                amc::support::error_message(std::move(err)));
        if (auto err = amc::support::write_text_file((guest_dir / "amc_wasm.h").string(), wasm_output.guest_c_header))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write C guest header",
                (guest_dir / "amc_wasm.h").string(), amc::support::error_message(std::move(err)));
        if (auto err = amc::support::write_text_file((guest_dir / "amc_wasm.c").string(), wasm_output.guest_c_source))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write C guest source",
                (guest_dir / "amc_wasm.c").string(), amc::support::error_message(std::move(err)));
    }

    if (!wasm_output.guest_as_source.empty()) {
        const fs::path guest_dir = output_dir / "guest" / "assemblyscript";
        if (auto err = amc::support::make_directories(guest_dir.string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create guest directory", guest_dir.string(),
                amc::support::error_message(std::move(err)));
        if (auto err = amc::support::write_text_file((guest_dir / "amc_wasm.ts").string(), wasm_output.guest_as_source))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write AssemblyScript guest",
                (guest_dir / "amc_wasm.ts").string(), amc::support::error_message(std::move(err)));
        if (auto err =
                amc::support::write_text_file((guest_dir / "asconfig.json").string(), wasm_output.guest_as_config))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write AssemblyScript config",
                (guest_dir / "asconfig.json").string(), amc::support::error_message(std::move(err)));
        if (auto err =
                amc::support::write_text_file((guest_dir / "package.json").string(), wasm_output.guest_as_package))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write AssemblyScript package",
                (guest_dir / "package.json").string(), amc::support::error_message(std::move(err)));
    }

    if (!wasm_output.guest_ts_types.empty()) {
        const fs::path guest_dir = output_dir / "guest" / "typescript";
        if (auto err = amc::support::make_directories(guest_dir.string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create guest directory", guest_dir.string(),
                amc::support::error_message(std::move(err)));
        if (auto err =
                amc::support::write_text_file((guest_dir / "amc_wasm.d.ts").string(), wasm_output.guest_ts_types))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write TypeScript declarations",
                (guest_dir / "amc_wasm.d.ts").string(), amc::support::error_message(std::move(err)));
        if (auto err =
                amc::support::write_text_file((guest_dir / "amc_wasm.js").string(), wasm_output.guest_ts_runtime))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write JavaScript runtime helper",
                (guest_dir / "amc_wasm.js").string(), amc::support::error_message(std::move(err)));
        if (auto err =
                amc::support::write_text_file((guest_dir / "package.json").string(), wasm_output.guest_ts_package))
            return fail(amc::ErrorCategory::IO, "generate", "cannot write TypeScript package",
                (guest_dir / "package.json").string(), amc::support::error_message(std::move(err)));
    }

    if (!wasm_output.bridge_header.empty()) {
        const fs::path bridge_dir = output_dir / "bridge";
        if (auto err = amc::support::make_directories(bridge_dir.string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create bridge directory", bridge_dir.string(),
                amc::support::error_message(std::move(err)));
        const auto write_bridge = [&](const char *name, const std::string &text) {
            const fs::path path = bridge_dir / name;
            if (auto err = amc::support::write_text_file(path.string(), text))
                return fail(amc::ErrorCategory::IO, "generate", "cannot write bridge file", path.string(),
                    amc::support::error_message(std::move(err)));
            return 0;
        };
        if (const int rc = write_bridge("amc_wasm_bridge.h", wasm_output.bridge_header); rc != 0) return rc;
        if (const int rc = write_bridge("amc_wasm_bridge.cpp", wasm_output.bridge_source); rc != 0) return rc;
        if (const int rc = write_bridge("amc_wasm_runtime.h", wasm_output.bridge_runtime_header); rc != 0) return rc;
        if (const int rc = write_bridge("amc_wasm_runtime.md", wasm_output.bridge_runtime_readme); rc != 0) return rc;
        if (!wasm_output.bridge_wamr.empty()) {
            if (const int rc = write_bridge("amc_wasm_wamr.cpp", wasm_output.bridge_wamr); rc != 0) return rc;
        }
        if (const int rc = write_bridge("amc_wasm_manifest.json", wasm_output.bridge_manifest); rc != 0) return rc;
    }
    return 0;
}

int generate_iwyu(const fs::path &provider, const fs::path &output) {
    if (generate_language != "cpp") return usage_error("generate -p iwyu currently supports only -l cpp");
    if (generate_config.empty()) return usage_error("generate -p iwyu expects -c <consumer.abic.toml>");
    try {
        const fs::path config_path = fs::absolute(generate_config);
        const auto config = toml::parse_file(config_path.string());
        const fs::path source_base = config_path.parent_path();
        const auto artifacts = amc::compilation::bring_artifact_paths(config, source_base);
        if (artifacts.empty())
            return fail(amc::ErrorCategory::CONFIG, "generate", "[[bring]].artifact is required for -p iwyu",
                config_path.string());
        if (artifacts.size() != 1)
            return fail(amc::ErrorCategory::CONFIG, "generate",
                "-p iwyu currently requires exactly one [[bring]].artifact", config_path.string());
        const fs::path scratch = fs::temp_directory_path() / ("amc-iwyu-" + amc::support::unique_process_suffix());
        if (auto err = amc::support::make_directories(scratch.string()))
            return fail(amc::ErrorCategory::IO, "generate", "cannot create temporary directory", scratch.string(),
                amc::support::error_message(std::move(err)));
        const fs::path frontend_artifact = scratch / "consumer.abix";
        std::string error;
        const fs::path frontend_provider = amc::compilation::provider_executable(provider, "cpp");
        const bool frontend_ok = amc::compilation::dispatch_provider(frontend_provider,
            amc::support::Capability::FRONTEND, config_path.string(), frontend_artifact.string(), error);
        if (!frontend_ok) {
            (void)amc::support::remove_path(scratch.string());
            return fail(amc::ErrorCategory::PROVIDER, "frontend", error, config_path.string());
        }
        amc::ABIModule target;
        if (!amc::read_abix(artifacts.front().string(), target, error)) {
            (void)amc::support::remove_path(scratch.string());
            return fail(read_error_category(error), "read_abix", error, artifacts.front().string());
        }
        const fs::path bring_sidecar = frontend_artifact.string() + ".bring.toml";
        if (!amc::compilation::filter_iwyu_module(config, source_base, bring_sidecar, target, error)) {
            (void)amc::support::remove_path(scratch.string());
            return fail(amc::ErrorCategory::VALIDATION, "generate", error, config_path.string());
        }
        const fs::path filtered = scratch / "iwyu.abix";
        if (!amc::write_abix(target, filtered.string(), error)) {
            (void)amc::support::remove_path(scratch.string());
            return fail(amc::ErrorCategory::IO, "write_abix", error, filtered.string());
        }
        const int rc = generate_cpp(provider, filtered, output, false);
        (void)amc::support::remove_path(scratch.string());
        return rc;
    } catch (const toml::parse_error &parse_error) {
        return fail(amc::ErrorCategory::CONFIG, "generate", std::string(parse_error.description()), generate_config);
    }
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
    {Language::WASM, generate_wasm},
};

}   // namespace

int cmd_generate(const cmd::ParsedArgs &args, bool backend, const fs::path &provider) {
    apply(args);
    const fs::path input = generate_input;
    const fs::path output = generate_output;
    if (generate_provider_mode != "full" && generate_provider_mode != "iwyu")
        return usage_error("generate --provider expects full or iwyu");
    if (generate_language.empty() || output.empty())
        return usage_error("generate expects -l cpp|lua|rust|zig|wasm -o <directory|file>");
    if (generate_provider_mode == "iwyu") {
        if (backend) return usage_error("generate -p iwyu is only available on generate");
        return generate_iwyu(provider, output);
    }
    if (input.empty()) return usage_error("generate expects an artifact input (or -c with -p iwyu)");
    const Language language = support::language_from(generate_language);
    for (const LanguageHandler &handler : kLanguageHandlers)
        if (handler.language == language) return handler.run(provider, input, output, backend);
    return usage_error("generate expects -l cpp|lua|rust|zig|wasm -o <directory|file>");
}

int cmd_frontend(const cmd::ParsedArgs &args, const fs::path &provider) {
    apply(args);
    const std::string &language = frontend_language;
    const fs::path config_path = frontend_config;
    const fs::path output_path = frontend_output;
    const Language language_kind = support::language_from(language);
    if (language.empty()
        || language_kind == Language::UNKNOWN
        || language_kind == Language::LUA
        || language_kind == Language::WASM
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
        amc::recompute_layout_hashes(module);
        amc::ir::recompute_call_abi(module);
        if (!amc::write_abix(module, output_path.string(), error))
            return fail(amc::ErrorCategory::IO, "write_abix", error, output_path.string());
    } catch (const toml::parse_error &e) {
        return fail(amc::ErrorCategory::CONFIG, "frontend", std::string(e.description()), config_path.string());
    }
    return 0;
}

cmd::App make_generate_app(const fs::path &provider, bool backend) {
    cmd::App app(backend ? "backend" : "generate");
    app.description(backend ? "Run a language backend directly" : "Project an artifact to a language backend")
        .arg(cmd::Arg("file").help("artifact to project (not required with -p iwyu -c)"))
        .option(cmd::Option('l')
                .long_opt("language")
                .takes_value()
                .value_name("cpp|lua|rust|zig|wasm")
                .help("Projection language"))
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Output directory or file"))
        .option(cmd::Option('c')
                .long_opt("config")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Consumer configuration for `-p iwyu`"))
        .option(cmd::Option('p')
                .long_opt("provider")
                .takes_value()
                .values({"full", "iwyu"})
                .help("Projection provider mode (default full; iwyu filters by bring declarations)"))
        .option(cmd::Option("rust-shared-metadata")
                .help("Use the separate `skl-abix-metadata` crate instead of embedding the ABIX metadata parser"))
        .option(cmd::Option("rust-embedded-metadata")
                .help("Embed the ABIX metadata parser in the Rust projection (the standalone default)"))
        .option(cmd::Option("rust-module")
                .help("Emit a module-safe Rust projection (no crate-level inner attributes) for build.rs / "
                      "OUT_DIR"))
        .option(cmd::Option("rust-no-metadata")
                .help("Omit the embedded ABIX Metadata Region and its reader (minimal binding file)"))
        .option(cmd::Option("lua-ffi").help(
            "Emit a LuaJIT FFI binding module (ffi.cdef + loader) instead of the Aue contract"))
        .option(cmd::Option("wasm-guest")
                .takes_value()
                .value_name("name")
                .multiple()
                .help("WASM guest SDK to emit (repeatable): rust, c, assemblyscript, typescript or all"))
        .option(cmd::Option("wasm-runtime")
                .values({"user", "wamr"})
                .help("Host runtime adapter (user = runtime-agnostic; wamr = reference adapter)"))
        .option(cmd::Option("wasm-contract-only").help("Write only the .wasmcontract sidecar"))
        .option(cmd::Option("wasm-no-bridge").help("Do not generate the host bridge"))
        .option(cmd::Option("wasm-strict").help("Fail on non-WASM-safe entities (default)"))
        .option(cmd::Option("wasm-no-strict").help("Skip non-WASM-safe entities with a warning instead of failing"))
        .option(
            cmd::Option("wasm-profile").takes_value().value_name("packed").help("Packed WASM profile version (100000)"))
        .option(cmd::Option("wasm-capability")
                .takes_value()
                .value_name("name")
                .multiple()
                .help("Capability declared by the WASM mod manifest (repeatable)"))
        .option(cmd::Option("wasm-feature")
                .takes_value()
                .value_name("name")
                .multiple()
                .help("ABIX WASM feature for the generated contract (repeatable; this build emits copy-in-out "
                      "only)"))
        .action([provider, backend](const cmd::ParsedArgs &args) { return cmd_generate(args, backend, provider); });
    return app;
}
cmd::App make_frontend_app(const fs::path &provider) {
    cmd::App app("frontend");
    app.description("Run one language frontend")
        .option(cmd::Option('l').long_opt("language").takes_value().value_name("cpp|rust|zig").help("Source language"))
        .option(cmd::Option('c')
                .long_opt("config")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Frontend configuration"))
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Output .abix artifact"))
        .action([provider](const cmd::ParsedArgs &args) { return cmd_frontend(args, provider); });
    return app;
}
}   // namespace skl::amc::cli

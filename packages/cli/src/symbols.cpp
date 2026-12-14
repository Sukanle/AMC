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

#include <cstdint>
#include "SKL/AMC/Private/Support/File.h"

#include <filesystem>

#include <toml++/toml.h>
#include <string>
#include <utility>
#include <vector>

#include <format>
#include <print>

#include <stdint.h>
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include <string_view>

module skl.amc.cli:symbols;
import skl.amc.cli;
import :private_commandline;
import skl.amc.artifact;
import skl.amc.platform;
import skl.amc.core;

namespace fs = std::filesystem;
using skl::amc::util::fail;
using skl::amc::util::g_error_format;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

std::string symbol_input;
std::string symbol_root;
std::string symbol_output;
std::string symbol_build_id;

void apply(const cmd::ParsedArgs &args) {
    symbol_input = positional(args, 0);
    symbol_root = value(args, "root");
    symbol_output = value(args, "output");
    symbol_build_id = value(args, "build-id");
}

}   // namespace

int cmd_symbols(const cmd::ParsedArgs &args, bool publish) {
    apply(args);
    {
        const fs::path input = symbol_input;
        const fs::path output = symbol_output;
        const fs::path root = symbol_root.empty() ? fs::path(amc::default_symbol_store_root()) : fs::path(symbol_root);
        const std::string &explicit_build_id = symbol_build_id;

        if (publish) {
            if (input.empty()) return usage_error("publish requires an input .abix or binary");
            auto bytes_or = amc::support::read_binary_file(input.string());
            if (!bytes_or)
                return fail(amc::ErrorCategory::IO, "publish", "cannot open input", input.string(),
                    bytes_or.getError().message());
            std::vector<uint8_t> bytes = std::move(*bytes_or);
            std::string error, key, meta, suffix;
            std::vector<uint8_t> artifact;
            if (amc::is_binary(bytes.data(), bytes.size())) {
                std::vector<uint8_t> build_id;
                if (!amc::read_build_id(bytes.data(), bytes.size(), build_id, error))
                    return fail(amc::ErrorCategory::FORMAT, "publish", error, input.string());
                key = amc::hex_encode(build_id.data(), build_id.size());
                if (!amc::find_binary_section(bytes.data(), bytes.size(), ".abix.metadata", artifact, error))
                    return fail(amc::ErrorCategory::FORMAT, "publish", error, input.string());
                amc::MetadataHeader header;
                if (!amc::read_metadata_header(artifact, header, error))
                    return fail(amc::ErrorCategory::FORMAT, "publish", error, input.string());
                meta = elf_meta_document(key, header);
                suffix = ".abixmeta";
            } else {
                amc::ABIModule module;
                if (!amc::load_module_source(input.string(), module, error))
                    return fail(read_error_category(error), "read_abix", error, input.string());
                amc::MetadataOptions options;
                std::vector<uint8_t> region;
                if (!amc::build_metadata_region(module, options, region, error))
                    return fail(amc::ErrorCategory::INTERNAL, "build_metadata_region", error, input.string());
                amc::MetadataHeader header;
                if (!amc::read_metadata_header(region, header, error))
                    return fail(amc::ErrorCategory::INTERNAL, "read_metadata_header", error, input.string());
                if (!explicit_build_id.empty()) {
                    if (!amc::normalize_build_id(explicit_build_id, key))
                        return usage_error("--build-id expects hexadecimal digits");
                } else if (amc::support::path_exists(input.string() + ".meta")) {
                    try {
                        const auto table = toml::parse_file(input.string() + ".meta");
                        const auto side = table["metadata"]["build_id"].value<std::string>();
                        std::string normalized;
                        if (side
                            && amc::normalize_build_id(*side, normalized)
                            && normalized.find_first_not_of('0') != std::string::npos)
                            key = normalized;
                    } catch (const toml::parse_error &) {
                        // A malformed sidecar is not fatal: fall back to MetadataID.
                    }
                }
                if (key.empty()) key = hash_key(header.metadata_id);
                artifact = bytes;
                meta = amc::metadata_meta_document(module, header);
                suffix = ".abix";
            }
            std::string stored_path;
            if (!amc::publish_symbol(root.string(), key, artifact, meta, suffix.c_str(), stored_path, error))
                return fail(amc::ErrorCategory::IO, "publish", error, input.string());
            std::print("published key={} path={}\n", key, stored_path);
            return 0;
        }

        std::string key;
        if (!explicit_build_id.empty()) {
            if (!amc::normalize_build_id(explicit_build_id, key))
                return usage_error("--build-id expects hexadecimal digits");
        } else {
            if (input.empty()) return usage_error("fetch requires a binary or --build-id");
            auto bytes_or = amc::support::read_binary_file(input.string());
            if (!bytes_or)
                return fail(amc::ErrorCategory::IO, "fetch", "cannot open input", input.string(),
                    bytes_or.getError().message());
            std::vector<uint8_t> bytes = std::move(*bytes_or);
            if (!amc::is_binary(bytes.data(), bytes.size()))
                return fail(amc::ErrorCategory::FORMAT, "fetch", "input is not an ELF or Mach-O binary", input.string(),
                    "pass --build-id to look up by id directly");
            std::vector<uint8_t> build_id;
            std::string error;
            if (!amc::read_build_id(bytes.data(), bytes.size(), build_id, error))
                return fail(amc::ErrorCategory::FORMAT, "fetch", error, input.string());
            key = amc::hex_encode(build_id.data(), build_id.size());
        }
        std::vector<uint8_t> artifact;
        std::string path, error;
        if (!amc::fetch_symbol(root.string(), key, artifact, path, error))
            return fail(amc::ErrorCategory::IO, "fetch", error);
        if (output.empty()) {
            std::print("{}\n", path);
            return 0;
        }
        if (auto err = amc::support::write_binary_file(output.string(), artifact))
            return fail(amc::ErrorCategory::IO, "fetch", "cannot write output", output.string(),
                amc::support::error_message(std::move(err)));
        std::print("fetched {} -> {}\n", path, output.string());
        return 0;
    }
}

cmd::App make_symbol_app(bool publish) {
    cmd::App app(publish ? "publish" : "fetch");
    app.description(publish ? "Publish an artifact to the symbol store" : "Fetch an artifact from the symbol store");
    cmd::Arg input("input");
    input.help("artifact or binary");
    if (publish) input.required();
    app.arg(std::move(input))
        .option(cmd::Option("root").takes_value().value_name("dir").help("Symbol store root"))
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Write the fetched artifact to a file"))
        .option(cmd::Option("build-id").takes_value().value_name("hex").help("Build id or metadata key"))
        .action([publish](const cmd::ParsedArgs &args) { return cmd_symbols(args, publish); });
    return app;
}
}   // namespace skl::amc::cli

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

module skl.amc.cli;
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

std::string metadata_input;
std::string metadata_format = "bin";
std::string metadata_output;
std::string metadata_build_id;
std::string metadata_lookup_export;
std::string metadata_lookup_name;
bool metadata_verify;
bool metadata_from_elf;
bool metadata_no_names;
bool metadata_no_hash_index;

void apply(const cmd::ParsedArgs &args) {
    metadata_input = positional(args, 0);
    metadata_format = value(args, "format", "bin");
    metadata_output = value(args, "output");
    metadata_build_id = value(args, "build-id");
    metadata_lookup_export = value(args, "lookup-export");
    metadata_lookup_name = value(args, "name");
    metadata_verify = flag(args, "verify");
    metadata_from_elf = flag(args, "from-elf");
    metadata_no_names = flag(args, "no-names");
    metadata_no_hash_index = flag(args, "no-hash-index");
}

void write_bytes(const fs::path &path, const std::vector<uint8_t> &bytes, const char *stage, int &rc) {
    if (auto err = amc::support::write_binary_file(path.string(), bytes))
        rc = fail(amc::ErrorCategory::IO, stage, "cannot write output", path.string(),
            amc::support::error_message(std::move(err)));
}
}   // namespace

int cmd_metadata(const cmd::ParsedArgs &args) {
    apply(args);
    {
        const fs::path input = metadata_input;
        const fs::path output = metadata_output;
        const std::string &format = metadata_format;
        const bool include_names = !metadata_no_names;
        const bool include_hash_index = !metadata_no_hash_index;
        const bool verify = metadata_verify;
        const bool from_elf_flag = metadata_from_elf;
        amc::Hash128 build_id{};
        if (!metadata_build_id.empty() && !parse_hash128(metadata_build_id, build_id))
            return usage_error("--build-id expects 32 hexadecimal digits");

        if (verify) {
            if (format != "text" && format != "json" && format != "bin")
                return usage_error("metadata --verify --format must be text or json");
            auto bytes_or = amc::support::read_binary_file(input.string());
            if (!bytes_or)
                return fail(amc::ErrorCategory::IO, "metadata", "cannot open input", input.string(),
                    bytes_or.getError().message());
            std::vector<uint8_t> bytes = std::move(*bytes_or);
            std::vector<uint8_t> region;
            std::string error;
            // A raw region starts with the manifest; an ELF/Mach-O binary
            // embeds it in the `.abix.metadata` section.
            if (from_elf_flag || amc::is_binary(bytes.data(), bytes.size())) {
                if (!amc::find_binary_section(bytes.data(), bytes.size(), ".abix.metadata", region, error))
                    return fail(amc::ErrorCategory::FORMAT, "metadata", error, input.string());
            } else {
                region = std::move(bytes);
            }
            amc::MetadataHeader header;
            if (!amc::read_metadata_header(region, header, error) || !amc::verify_metadata_region(region, error))
                return fail(amc::ErrorCategory::VALIDATION, "verify_metadata", error, input.string());
            if (format == "json") {
                std::print("{}", amc::metadata_header_to_json(header));
            } else {
                std::print("metadata: valid metadata_id=0X{:x}{:x} types={} fields={} functions={} symbols={}\n",
                    header.metadata_id.hi, header.metadata_id.lo, header.type_count, header.field_count,
                    header.function_count, header.symbol_count);
            }
            return 0;
        }

        if (from_elf_flag) {
            if (format != "bin" && format != "json")
                return usage_error("metadata --from-elf supports --format bin or json");
            auto bytes_or = amc::support::read_binary_file(input.string());
            if (!bytes_or)
                return fail(amc::ErrorCategory::IO, "metadata", "cannot open input", input.string(),
                    bytes_or.getError().message());
            std::vector<uint8_t> bytes = std::move(*bytes_or);
            std::vector<uint8_t> region;
            std::string error;
            if (!amc::find_binary_section(bytes.data(), bytes.size(), ".abix.metadata", region, error))
                return fail(amc::ErrorCategory::FORMAT, "metadata", error, input.string());
            amc::MetadataHeader header;
            if (!amc::read_metadata_header(region, header, error))
                return fail(amc::ErrorCategory::FORMAT, "read_metadata_header", error, input.string());
            if (!amc::verify_metadata_region(region, error))
                return fail(amc::ErrorCategory::VALIDATION, "verify_metadata", error, input.string());
            if (format == "json") {
                std::print("{}", amc::metadata_header_to_json(header));
                return 0;
            }
            if (output.empty()) {
                std::print("{}", std::string_view(reinterpret_cast<const char *>(region.data()), region.size()));
                return 0;
            }
            int rc = 0;
            write_bytes(output, region, "metadata", rc);
            return rc;
        }

        if (format != "bin" && format != "meta" && format != "json")
            return usage_error("metadata --format must be bin, meta or json");

        amc::ABIModule module;
        std::string error;
        if (!amc::load_module_source(input.string(), module, error))
            return fail(read_error_category(error), "read_abix", error, input.string());

        amc::MetadataOptions options;
        options.build_id = build_id;
        options.include_names = include_names;
        options.include_hash_index = include_hash_index;
        std::vector<uint8_t> region;
        if (!amc::build_metadata_region(module, options, region, error))
            return fail(amc::ErrorCategory::INTERNAL, "build_metadata_region", error, input.string());
        amc::MetadataHeader header;
        if (!amc::read_metadata_header(region, header, error))
            return fail(amc::ErrorCategory::INTERNAL, "read_metadata_header", error, input.string());

        if (!metadata_lookup_export.empty()) {
            amc::Hash128 signature{};
            if (!parse_hash128(metadata_lookup_export, signature))
                return usage_error("--lookup-export expects 32 hexadecimal digits");
            amc::CAbiExportLookup result;
            if (!amc::lookup_c_abi_export(region, signature, metadata_lookup_name, result, error))
                return fail(amc::ErrorCategory::VALIDATION, "lookup_export", error, input.string());
            const char *status = result.status == amc::CAbiExportLookupStatus::FOUND     ? "found"
                               : result.status == amc::CAbiExportLookupStatus::AMBIGUOUS ? "ambiguous"
                                                                                         : "not_found";
            if (format == "json") {
                std::print(
                    "{{\"status\":\"{}\",\"hash_candidates\":{},\"full_matches\":{},\"function\":\"{}\","
                    "\"symbol\":\"{}\",\"function_index\":{}}}\n",
                    status, result.hash_candidates, result.full_matches, result.function.name, result.function.symbol,
                    result.function.function_index);
            } else {
                std::print(
                    "export: status={} hash_candidates={} full_matches={} function={} symbol={} function_index={}\n",
                    status, result.hash_candidates, result.full_matches, result.function.name, result.function.symbol,
                    result.function.function_index);
            }
            return result.status == amc::CAbiExportLookupStatus::FOUND     ? 0
                 : result.status == amc::CAbiExportLookupStatus::AMBIGUOUS ? 2
                                                                           : 1;
        }

        if (format == "bin") {
            if (output.empty()) {
                std::print("{}", std::string_view(reinterpret_cast<const char *>(region.data()), region.size()));
                return 0;
            }
            int rc = 0;
            write_bytes(output, region, "metadata", rc);
            return rc;
        }

        const std::string rendered =
            format == "json" ? amc::metadata_header_to_json(header) : amc::metadata_meta_document(module, header);
        if (output.empty()) {
            std::print("{}", rendered);
            return 0;
        }
        if (auto err = amc::support::write_text_file(output.string(), rendered))
            return fail(amc::ErrorCategory::IO, "metadata", "cannot write output", output.string(),
                amc::support::error_message(std::move(err)));
        return 0;
    }
}

cmd::App make_metadata_app() {
    cmd::App app("metadata");
    app.description("Read, verify or extract a metadata region")
        .arg(cmd::Arg("input").help("artifact or binary").required())
        .option(cmd::Option("format").values({"bin", "meta", "json", "text"}).help("Output format"))
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Write output to a file"))
        .option(cmd::Option("build-id").takes_value().value_name("hex").help("Override the build id"))
        .option(cmd::Option("lookup-export")
                .takes_value()
                .value_name("hash")
                .help("Look up a C ABI export by 128-bit signature hash"))
        .option(cmd::Option("name").takes_value().value_name("canonical").help("Canonical name for --lookup-export"))
        .option(cmd::Option("verify").help("Verify an existing region or binary"))
        .option(cmd::Option("from-elf").help("Read the region from an ELF/Mach-O binary"))
        .option(cmd::Option("no-names").help("Omit names"))
        .option(cmd::Option("no-hash-index").help("Omit the hash index"))
        .action(cmd_metadata);
    return app;
}
}   // namespace skl::amc::cli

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

#include "SKL/AMC/Private/Support/File.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <format>
#include <print>

#include <stdint.h>
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"

module skl.amc.cli:diff;
import skl.amc.cli;
import :private_commandline;
import skl.amc.backend;
import skl.amc.lang;
import skl.amc.pass;
import skl.amc.artifact;
import skl.amc.core;

namespace fs = std::filesystem;
using skl::amc::util::fail;
using skl::amc::util::g_error_format;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

bool is_wasm_contract_path(const std::string &path) {
    constexpr std::string_view suffix = ".wasmcontract.json";
    return path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool read_wasm_contract(const std::string &path, amc::lang::wasm::WasmContract &contract, std::string &error) {
    auto text = amc::support::read_text_file(path);
    if (!text) {
        error = text.getError().message();
        return false;
    }
    return amc::lang::wasm::parse_wasm_contract_json(*text, contract, error);
}

int diff_wasm_contracts(const std::string &source_path, const std::string &target_path, const std::string &format) {
    if (format != "text" && format != "json")
        return usage_error("diff --format must be text or json for .wasmcontract.json");
    amc::lang::wasm::WasmContract source, target;
    std::string error;
    if (!read_wasm_contract(source_path, source, error))
        return fail(amc::ErrorCategory::FORMAT, "read_wasm_contract", error, source_path);
    if (!read_wasm_contract(target_path, target, error))
        return fail(amc::ErrorCategory::FORMAT, "read_wasm_contract", error, target_path);
    if (source.profile_version != amc::lang::wasm::kProfileVersion
        || target.profile_version != amc::lang::wasm::kProfileVersion) {
        std::print(stderr, "wasm.mismatch.profile_version: unsupported profile version\n");
        return 1;
    }
    if (source.contract_version != amc::lang::wasm::kContractVersion
        || target.contract_version != amc::lang::wasm::kContractVersion) {
        std::print(stderr, "wasm.mismatch.contract_version: unsupported contract version\n");
        return 1;
    }
    const auto diff = amc::lang::wasm::diff_wasm_contracts(source, target);
    std::print("{}", format == "json" ? amc::lang::wasm::wasm_contract_diff_to_json(diff)
                                      : amc::lang::wasm::wasm_contract_diff_to_text(diff));
    if (!(source.contract_id == target.contract_id))
        std::print(stderr, "wasm.mismatch.contract_id: {} != {}\n",
            amc::lang::wasm::hash128_contract_string(source.contract_id),
            amc::lang::wasm::hash128_contract_string(target.contract_id));
    return diff.identical ? 0 : 1;
}

}   // namespace

int cmd_diff(const std::string &source_path, const std::string &target_path, const std::string &output,
    const std::string &format, bool compatibility) {
    // Keep the artifact paths as std::string: the load/write helpers take a
    // portable string path, while std::filesystem::path::string_type is
    // std::wstring on Windows and does not implicitly convert.
    const bool wasm_contract = is_wasm_contract_path(source_path) || is_wasm_contract_path(target_path);
    if (wasm_contract) {
        if (compatibility) return usage_error("compatibility does not accept .wasmcontract.json");
        if (!output.empty()) return usage_error("diff of .wasmcontract.json does not accept -o");
        if (!is_wasm_contract_path(source_path) || !is_wasm_contract_path(target_path))
            return usage_error("both diff inputs must be .wasmcontract.json");
        return diff_wasm_contracts(source_path, target_path, format);
    }
    if (format != "text") return usage_error("diff --format is only supported for .wasmcontract.json");
    {
        if (compatibility && !output.empty()) return usage_error("compatibility does not accept -o; use diff");
        amc::ABIModule source, target;
        std::string error;
        if (!amc::load_module_source(source_path, source, error))
            return fail(read_error_category(error), "read_abix", error, source_path);
        if (!amc::load_module_source(target_path, target, error))
            return fail(read_error_category(error), "read_abix", error, target_path);
        if (!amc::validate(source, error) || !amc::validate(target, error))
            return fail(amc::ErrorCategory::VALIDATION, "validate", error);

        // `diff` and `compatibility` are binary-compatibility gates, not
        // "can an adapter be generated" reports. Use the same change model as
        // `verify` so removed/added entries cannot disappear from the output.
        amc::VerifyResult verdict;
        if (!amc::verify_modules(source, target, verdict, error))
            return fail(amc::ErrorCategory::INTERNAL, "verify_modules", error);
        verdict.contract_path = source_path;
        verdict.implementation_path = target_path;
        std::print("{}", amc::verify_result_to_text(verdict));

        if (!output.empty()) {
            amc::ABIModule report;
            amc::pass::Context context;
            context.strict = false;
            amc::diagnostics::DiagnosticList diagnostics;
            if (!amc::pass::build_compatibility_report(source, target, report, context, diagnostics)) {
                const std::string message = diagnostics.empty() ? error : diagnostics.front().message;
                return fail(amc::ErrorCategory::COMPATIBILITY, "build_compatibility", message);
            }
            if (!amc::write_abix(report, output, error))
                return fail(amc::ErrorCategory::IO, "write_abix", error, output);
        }
        // `compatibility` is the binary gate: an encoding-only change is
        // layout/call-ABI compatible even though the contract changed.
        return (compatibility ? verdict.binary_compatible : verdict.consistent) ? 0 : 1;
    }
}

cmd::App make_diff_app(bool compatibility) {
    cmd::App app(compatibility ? "compatibility" : "diff");
    app.description("Compare two artifacts")
        .arg(cmd::Arg("source").help("contract artifact").required())
        .arg(cmd::Arg("target").help("implementation artifact").required())
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_name("report.abix")
                .help("Write the compatibility report"))
        .option(cmd::Option("format").takes_value().help("Output format for .wasmcontract.json diffs (text|json)"))
        .action([compatibility](const cmd::ParsedArgs &args) {
            return cmd_diff(positional(args, 0), positional(args, 1), value(args, "output"),
                value(args, "format", "text"), compatibility);
        });
    return app;
}

}   // namespace skl::amc::cli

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
#include "SKL/AMC/Support/CommandLine.h"
#include "SKL/AMC/CLI/Support.h"
#include "SKL/AMC/Support/Process.h"
#include "SKL/AMC/Backend/Wasm/Canonical.h"
#include "SKL/AMC/Backend/Wasm/Contract.h"
#include "SKL/AMC/Core/Adapter.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Diagnostics/Error.h"
#include "SKL/AMC/Artifact/Metadata.h"
#include "SKL/AMC/Artifact/Reflect.h"
#include "SKL/AMC/IR/Verify.h"
#include "SKL/AMC/IR/CallAbi.h"
#include "SKL/AMC/Diagnostics/Verify.h"
#include "SKL/AMC/Pass/Compatibility.h"
#include "SKL/AMC/Util/Error.h"
#include "SKL/AMC/Compilation/Config.h"
#include "SKL/AMC/Compilation/Provider.h"

#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <llvm/Support/CommandLine.h>

#include <fmt/format.h>

namespace fs = std::filesystem;
using skl::amc::util::fail;
using skl::amc::util::g_error_format;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

llvm::cl::SubCommand verify_subcommand("verify", "Verify a contract against an implementation");
llvm::cl::list<std::string> verify_inputs(llvm::cl::Positional,
    llvm::cl::desc("[<contract.abix> <implementation.abix>]"), llvm::cl::ZeroOrMore,
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(verify_subcommand));
llvm::cl::opt<std::string> verify_config("c", llvm::cl::desc("Build a frontend result from a configuration"),
    llvm::cl::value_desc("file.abic.toml"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(verify_subcommand));
llvm::cl::opt<std::string> verify_build_dir("B", llvm::cl::desc("Build directory"), llvm::cl::value_desc("dir"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(verify_subcommand));
llvm::cl::opt<std::string> verify_format("format", llvm::cl::desc("Output format"),
    llvm::cl::value_desc("text|json|diagnostics|diagnostics-json"), llvm::cl::init("text"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(verify_subcommand), support::format_callback());
llvm::cl::opt<bool> verify_allow_unsupported_call_abi("allow-unsupported-call-abi",
    llvm::cl::desc("Do not fail when a target has no call-ABI classifier (layout-only verification)"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(verify_subcommand));
llvm::cl::opt<bool> verify_wasm_contract("wasm-contract",
    llvm::cl::desc("Verify two .wasmcontract.json sidecars (WASM-safe subset)"), llvm::cl::cat(support::cli_category()),
    llvm::cl::sub(verify_subcommand));

// A missing classifier is not evidence of compatibility. Keep this in the CLI
// rather than the shared artifact-layer library: it is a verification policy,
// not a new exported symbol.
void report_unsupported_call_abi(
    const amc::ABIModule &contract, const amc::ABIModule &implementation, amc::VerifyResult &result) {
    if (contract.functions.empty() && implementation.functions.empty()) return;
    amc::ir::CallAbiTarget target;
    const bool contract_supported = amc::ir::call_abi_target_for_module(contract, target);
    const bool implementation_supported = amc::ir::call_abi_target_for_module(implementation, target);
    if (contract_supported && implementation_supported) return;
    const uint32_t arch = contract_supported ? implementation.arch : contract.arch;
    result.consistent = false;
    result.changes.push_back({amc::ChangeKind::CALL_ABI_UNSUPPORTED, {}, {},
        fmt::format("no call-ABI classifier for arch {}; call compatibility is unverified", arch)});
}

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

int verify_wasm_contracts(const std::vector<std::string> &paths, const std::string &format) {
    if (paths.size() != 2) return usage_error("verify --wasm-contract expects two .wasmcontract.json files");
    if (format != "text" && format != "json")
        return usage_error("verify --wasm-contract supports --format text or json");

    amc::lang::wasm::WasmContract expected, actual;
    std::string error;
    if (!read_wasm_contract(paths[0], expected, error))
        return fail(amc::ErrorCategory::FORMAT, "read_wasm_contract", error, paths[0]);
    if (!read_wasm_contract(paths[1], actual, error))
        return fail(amc::ErrorCategory::FORMAT, "read_wasm_contract", error, paths[1]);

    if (expected.profile_version != amc::lang::wasm::kProfileVersion
        || actual.profile_version != amc::lang::wasm::kProfileVersion) {
        fmt::print(stderr, "wasm.mismatch.profile_version: expected {} and {}, got {} and {}\n",
            amc::lang::wasm::kProfileVersion, amc::lang::wasm::kProfileVersion, expected.profile_version,
            actual.profile_version);
        return 1;
    }
    if (expected.contract_version != amc::lang::wasm::kContractVersion
        || actual.contract_version != amc::lang::wasm::kContractVersion) {
        fmt::print(stderr, "wasm.mismatch.contract_version: expected {} and {}, got {} and {}\n",
            amc::lang::wasm::kContractVersion, amc::lang::wasm::kContractVersion, expected.contract_version,
            actual.contract_version);
        return 1;
    }

    const auto diff = amc::lang::wasm::diff_wasm_contracts(expected, actual);
    fmt::print("{}", format == "json" ? amc::lang::wasm::wasm_contract_diff_to_json(diff)
                                      : amc::lang::wasm::wasm_contract_diff_to_text(diff));
    if (!(expected.contract_id == actual.contract_id))
        fmt::print(stderr, "wasm.mismatch.contract_id: {} != {}\n",
            amc::lang::wasm::hash128_contract_string(expected.contract_id),
            amc::lang::wasm::hash128_contract_string(actual.contract_id));
    return diff.identical ? 0 : 1;
}

}   // namespace

int cmd_verify(const fs::path &provider) {
    const fs::path config_path = verify_config.getValue();
    const fs::path build_dir = verify_build_dir.empty() ? fs::path{} : fs::absolute(verify_build_dir.getValue());
    const std::vector<std::string> positionals(verify_inputs.begin(), verify_inputs.end());
    const std::string &format = verify_format;
    {
        if (format != "text" && format != "json" && format != "diagnostics" && format != "diagnostics-json")
            return usage_error("verify --format must be text, json, diagnostics or diagnostics-json");
        const bool json_output = format == "json";
        const bool diagnostics = format == "diagnostics";
        const bool diagnostics_json = format == "diagnostics-json";

        const bool wasm_contract = verify_wasm_contract.getValue()
                                || (positionals.size() == 2
                                    && is_wasm_contract_path(positionals[0])
                                    && is_wasm_contract_path(positionals[1]));
        if (wasm_contract) return verify_wasm_contracts(positionals, format);

        if (!positionals.empty()) {
            // Two-file form: amc verify <contract.abix> <implementation.abix>
            if (positionals.size() != 2)
                return usage_error("verify expects <contract.abix> <implementation.abix> or -c <file>.abic.toml");
            amc::ABIModule contract, implementation;
            std::string error;
            if (!amc::load_module_source(positionals[0], contract, error))
                return fail(read_error_category(error), "read_abix", error, positionals[0]);
            if (!amc::load_module_source(positionals[1], implementation, error))
                return fail(read_error_category(error), "read_abix", error, positionals[1]);
            amc::VerifyResult result;
            amc::pass::Context context;
            context.strict = false;
            amc::diagnostics::DiagnosticList compatibility_diagnostics;
            if (!amc::pass::compare_modules(contract, implementation, result, context, compatibility_diagnostics))
                return fail(amc::ErrorCategory::INTERNAL, "verify", error);
            if (!verify_allow_unsupported_call_abi) report_unsupported_call_abi(contract, implementation, result);
            result.contract_path = positionals[0];
            result.implementation_path = positionals[1];
            if (diagnostics)
                fmt::print("{}", abi_diagnostics(contract, result));
            else if (diagnostics_json)
                fmt::print("{}", abi_diagnostics_json(contract, result));
            else
                fmt::print("{}", json_output ? amc::verify_report_to_json({result}, result.consistent)
                                             : amc::verify_report_to_text({result}));
            if (diagnostics_json) fmt::print("\n");
            return result.consistent ? 0 : 1;
        }

        if (config_path.empty())
            return usage_error("verify expects <contract.abix> <implementation.abix> or -c <file>.abic.toml");

        try {
            const auto config = toml::parse_file(config_path.string());
            const auto *imports = config["import"].as_array();
            if (!imports || imports->size() != 1)
                return fail(
                    amc::ErrorCategory::CONFIG, "verify", "MVP requires exactly one [[import]]", config_path.string());
            std::vector<amc::compilation::ExportSpec> exports;
            std::string error;
            if (!amc::compilation::parse_exports(config, exports, error))
                return fail(amc::ErrorCategory::CONFIG, "verify", error, config_path.string());
            const auto *import_table = (*imports)[0].as_table();
            std::vector<std::string> import_symbols;
            if (import_table)
                if (const auto *symbols = (*import_table)["symbols"].as_array())
                    for (auto &&value : *symbols)
                        import_symbols.push_back(value.value_or(std::string{}));
            const std::string language =
                import_table ? import_table->get("language")->value_or(std::string("cpp")) : "cpp";
            const fs::path frontend = amc::compilation::provider_executable(provider, language);

            const fs::path base = build_dir.empty() ? fs::absolute(config_path).parent_path() : build_dir;
            const std::string process_suffix = amc::support::unique_process_suffix();
            const fs::path temporary = base / ".amc" / ("verify-frontend-" + process_suffix + ".abix");
            if (auto err = amc::support::make_directories(temporary.parent_path().string()))
                return fail(amc::ErrorCategory::IO, "verify", "cannot create build directory", base.string(),
                    amc::support::error_message(std::move(err)));
            if (!amc::compilation::dispatch_provider(
                    frontend, amc::support::Capability::FRONTEND, config_path, temporary, error))
                return fail(amc::ErrorCategory::PROVIDER, "frontend", error, config_path.string());

            amc::ABIModule full;
            if (!amc::read_abix(temporary.string(), full, error))
                return fail(read_error_category(error), "read_abix", error, temporary.string());
            full.package_name = config["package"]["name"].value_or("cpp");
            full.package_version = config["package"]["version"].value_or("");
            if (!amc::resolve_symbols(full, import_symbols, error))
                return fail(amc::ErrorCategory::VALIDATION, "symbols", error, config_path.string());
            amc::recompute_layout_hashes(full);

            std::vector<amc::VerifyResult> results;
            std::string diagnostics_buffer;
            amc::diagnostics::DiagnosticList diagnostic_list;
            bool consistent = true;
            for (size_t index = 0; index < exports.size(); ++index) {
                const auto &spec = exports[index];
                const fs::path reference = spec.output.is_absolute() ? spec.output : base / spec.output;
                if (!amc::support::path_exists(reference.string())) {
                    llvm::consumeError(amc::support::remove_path(temporary.string()));
                    return fail(amc::ErrorCategory::IO, "verify", "reference contract artifact not found",
                        reference.string(), "build the contract before verifying");
                }
                amc::ABIModule projected;
                if (!amc::project_symbols(full, spec.symbols, projected, error))
                    return fail(amc::ErrorCategory::VALIDATION, "project_symbols", error, config_path.string());
                const fs::path fresh = base / ".amc" / fmt::format("verify-{}-{}.abix", process_suffix, index);
                amc::ir::recompute_call_abi(projected);
                if (!amc::write_abix(projected, fresh.string(), error))
                    return fail(amc::ErrorCategory::IO, "write_abix", error, fresh.string());

                amc::ABIModule contract;
                if (!amc::read_abix(reference.string(), contract, error))
                    return fail(read_error_category(error), "read_abix", error, reference.string());
                amc::VerifyResult result;
                amc::pass::Context context;
                context.strict = false;
                amc::diagnostics::DiagnosticList compatibility_diagnostics;
                if (!amc::pass::compare_modules(contract, projected, result, context, compatibility_diagnostics))
                    return fail(amc::ErrorCategory::INTERNAL, "verify", error);
                if (!verify_allow_unsupported_call_abi) report_unsupported_call_abi(contract, projected, result);
                result.contract_path = reference.string();
                result.implementation_path = config_path.string() + " (regenerated)";
                consistent = consistent && result.consistent;
                if (diagnostics) diagnostics_buffer += abi_diagnostics(contract, result);
                if (diagnostics_json) {
                    auto converted = amc::diagnostics::from_verify_result(contract, result);
                    diagnostic_list.insert(diagnostic_list.end(), std::make_move_iterator(converted.begin()),
                        std::make_move_iterator(converted.end()));
                }
                results.push_back(std::move(result));
                llvm::consumeError(amc::support::remove_path(fresh.string()));
            }
            llvm::consumeError(amc::support::remove_path(temporary.string()));

            if (diagnostics)
                fmt::print("{}", diagnostics_buffer);
            else if (diagnostics_json)
                fmt::print("{}\n", amc::diagnostics::diagnostics_to_json(diagnostic_list));
            else
                fmt::print("{}", json_output ? amc::verify_report_to_json(results, consistent)
                                             : amc::verify_report_to_text(results));
            return consistent ? 0 : 1;
        } catch (const toml::parse_error &error) {
            return fail(amc::ErrorCategory::CONFIG, "verify", std::string(error.description()), config_path.string());
        }
    }
}

namespace {

llvm::cl::SubCommand target_subcommand("target", "Inspect or verify target facts");
llvm::cl::opt<std::string> target_input(llvm::cl::Positional, llvm::cl::desc("<file.abix|binary>"), llvm::cl::Required,
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(target_subcommand));
llvm::cl::opt<std::string> target_expect("expect", llvm::cl::desc("Expected target facts"),
    llvm::cl::value_desc("arch=..,os=.."), llvm::cl::cat(support::cli_category()), llvm::cl::sub(target_subcommand));
llvm::cl::opt<std::string> target_format("format", llvm::cl::desc("Output format"), llvm::cl::value_desc("text|json"),
    llvm::cl::init("text"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(target_subcommand),
    support::format_callback());

const char *target_status_name(amc::TargetVerificationStatus status) {
    return skl::amc::reflect::enum_name(status, "unverifiable");
}

// Parse `key=value,key=value` into a TargetExpectation (0 = do not check).
amc::TargetExpectation parse_expectation(const std::string &spec) {
    amc::TargetExpectation expected;
    size_t start = 0;
    while (start <= spec.size()) {
        const size_t comma = spec.find(',', start);
        const std::string pair = spec.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        const size_t equals = pair.find('=');
        if (equals != std::string::npos) {
            const std::string key = pair.substr(0, equals);
            uint32_t value = 0;
            try {
                value = static_cast<uint32_t>(std::stoul(pair.substr(equals + 1)));
            } catch (...) {
                value = 0;
            }
            if (key == "arch")
                expected.arch = value;
            else if (key == "os")
                expected.os = value;
            else if (key == "abi")
                expected.target_abi = value;
            else if (key == "pointer_bits")
                expected.pointer_bits = value;
            else if (key == "endianness")
                expected.endianness = value;
            else if (key == "calling_convention")
                expected.calling_convention = value;
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return expected;
}

}   // namespace

// `amc target <file.abix|binary> [--expect arch=..,os=..] [--format text|json]`
//
// Prints the recorded target description, or verifies it against an expected
// target. Verification reports platform / layout / calling convention
// independently; an unknown fact is `unverifiable`, never `compatible`. Exit
// status is 1 when any checked dimension is incompatible.
int cmd_target() {
    const fs::path input = target_input.getValue();
    const std::string &expect = target_expect;
    const std::string &format = target_format;
    if (format != "text" && format != "json") return usage_error("target --format must be text or json");

    amc::ABIModule module;
    std::string error;
    if (!amc::load_module_source(input.string(), module, error))
        return fail(read_error_category(error), "read_abix", error, input.string());
    amc::MetadataOptions options;
    std::vector<uint8_t> region;
    if (!amc::build_metadata_region(module, options, region, error))
        return fail(amc::ErrorCategory::INTERNAL, "target", error, input.string());
    amc::TargetDescription target;
    if (!amc::read_target_description(region, target, error))
        return fail(amc::ErrorCategory::INTERNAL, "target", error, input.string());

    if (expect.empty()) {
        if (format == "json")
            fmt::print(
                "{{\"schema\":\"abix.target/1\",\"present\":{},\"arch\":{},\"os\":{},\"abi\":{},\"compiler\":{},"
                "\"calling_convention\":{},\"pointer_bits\":{},\"endianness\":{}}}\n",
                target.present, target.arch, target.os, target.target_abi, target.compiler, target.calling_convention,
                target.pointer_bits, target.endianness);
        else if (!target.present)
            fmt::print("target: (none recorded)\n");
        else
            fmt::print("target: arch={} os={} abi={} compiler={} cc={} pointer_bits={} endianness={}\n", target.arch,
                target.os, target.target_abi, target.compiler, target.calling_convention, target.pointer_bits,
                target.endianness);
        return 0;
    }

    amc::AbiVerificationReport report;
    if (!amc::verify_abi(region, parse_expectation(expect), report, error))
        return fail(amc::ErrorCategory::INTERNAL, "target", error, input.string());
    const bool incompatible = report.platform == amc::TargetVerificationStatus::INCOMPATIBLE
                           || report.layout == amc::TargetVerificationStatus::INCOMPATIBLE
                           || report.calling_convention == amc::TargetVerificationStatus::INCOMPATIBLE;
    if (format == "json") {
        std::string reasons;
        for (const auto &reason : report.reasons) {
            if (!reasons.empty()) reasons += ",";
            reasons += "\"" + reason + "\"";
        }
        fmt::print(
            "{{\"schema\":\"abix.target/1\",\"platform\":\"{}\",\"layout\":\"{}\",\"calling_convention\":\"{}\","
            "\"reasons\":[{}]}}\n",
            target_status_name(report.platform), target_status_name(report.layout),
            target_status_name(report.calling_convention), reasons);
    } else {
        fmt::print("platform: {}\nlayout: {}\ncalling_convention: {}\n", target_status_name(report.platform),
            target_status_name(report.layout), target_status_name(report.calling_convention));
        for (const auto &reason : report.reasons)
            fmt::print("  - {}\n", reason);
    }
    return incompatible ? 1 : 0;
}

namespace {
const bool verify_registered = amc::support::register_command_handler(amc::support::Command::VERIFY,
    [](const fs::path &executable_dir) { return cmd_verify(executable_dir / "amc-cpp"); });
const bool target_registered = amc::support::register_command_handler(
    amc::support::Command::TARGET, [](const fs::path &) { return cmd_target(); });
}   // namespace

}   // namespace skl::amc::cli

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
#include "SKL/AMC/Support/CommandLine.h"
#include "SKL/AMC/CLI/Support.h"
#include "SKL/AMC/Core/Adapter.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Diagnostics/Error.h"
#include "SKL/AMC/Artifact/Metadata.h"
#include "SKL/AMC/IR/Verify.h"
#include "SKL/AMC/Pass/TypeMapping.h"
#include "SKL/AMC/Util/Error.h"

#include <filesystem>
#include <string>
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

llvm::cl::SubCommand diff_subcommand("diff", "Compare two artifacts");
llvm::cl::SubCommand compatibility_subcommand("compatibility", "Compare two artifacts");
llvm::cl::SubCommandGroup diff_group{&diff_subcommand, &compatibility_subcommand};
llvm::cl::opt<std::string> diff_source(llvm::cl::Positional, llvm::cl::desc("<source.abix>"), llvm::cl::Required,
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(diff_group));
llvm::cl::opt<std::string> diff_target(llvm::cl::Positional, llvm::cl::desc("<target.abix>"), llvm::cl::Required,
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(diff_group));
llvm::cl::opt<std::string> diff_output("o", llvm::cl::desc("Write the compatibility report"),
    llvm::cl::value_desc("report.abix"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(diff_group));

}   // namespace

int cmd_diff(bool compatibility) {
    // Keep the artifact paths as std::string: the load/write helpers take a
    // portable string path, while std::filesystem::path::string_type is
    // std::wstring on Windows and does not implicitly convert.
    const std::string source_path = diff_source.getValue();
    const std::string target_path = diff_target.getValue();
    const std::string output = diff_output.getValue();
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
        fmt::print("{}", amc::verify_result_to_text(verdict));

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

namespace {
const bool diff_registered = amc::support::register_command_handler(
    amc::support::Command::DIFF, [](const fs::path &) { return cmd_diff(false); });
const bool compatibility_registered = amc::support::register_command_handler(
    amc::support::Command::COMPATIBILITY, [](const fs::path &) { return cmd_diff(true); });
}   // namespace

}   // namespace skl::amc::cli

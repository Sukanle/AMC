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
// Surface coverage gate: compare the exports a compiled binary actually carries
// with the surface an `.abix` artifact declares. `amc diff` can only compare two
// artifacts, so an undeclared export is invisible to it.
#include "SKL/AMC/Support/CommandLine.h"
#include "SKL/AMC/CLI/Support.h"
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Diagnostics/Error.h"
#include "SKL/AMC/Artifact/Metadata.h"
#include "SKL/AMC/Query/Coverage.h"
#include "SKL/AMC/Util/Error.h"

#include <string>
#include <string_view>
#include <vector>

#include <llvm/Support/CommandLine.h>

#include <fmt/format.h>

using skl::amc::util::fail;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

llvm::cl::SubCommand coverage_subcommand("coverage", "Report binary exports that an artifact does not declare");
llvm::cl::opt<std::string> coverage_artifact(llvm::cl::Positional, llvm::cl::desc("<artifact.abix>"),
    llvm::cl::Required, llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::list<std::string> coverage_binaries("binary",
    llvm::cl::desc("Shared library, executable or archive to inspect (repeatable)"), llvm::cl::value_desc("path"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::opt<std::string> coverage_format("format", llvm::cl::desc("Output format"), llvm::cl::value_desc("text|json"),
    llvm::cl::init("text"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand),
    support::format_callback());
llvm::cl::opt<bool> coverage_dwarf("dwarf",
    llvm::cl::desc("Also read linkage-named functions from .debug_info (needs a -g build)"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::opt<bool> coverage_pdb("pdb",
    llvm::cl::desc("Also read function symbols from the Windows PDB the image references"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::opt<std::string> coverage_pdb_path("pdb-path",
    llvm::cl::desc("Read the PDB at this path instead of the one the image references (implies --pdb)"),
    llvm::cl::value_desc("path"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::opt<bool> coverage_layouts("layouts",
    llvm::cl::desc("Compare declared type layouts with debug info; implies --dwarf and --pdb"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::opt<bool> coverage_include_std("include-std",
    llvm::cl::desc("Keep std:: / __gnu_cxx:: / __cxxabiv1:: symbols"), llvm::cl::cat(support::cli_category()),
    llvm::cl::sub(coverage_subcommand));
llvm::cl::list<std::string> coverage_ignore("ignore", llvm::cl::desc("Ignore symbols containing this substring"),
    llvm::cl::value_desc("text"), llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::opt<bool> coverage_strict("strict",
    llvm::cl::desc("Also fail on declared-but-unobserved functions and, with --layouts, records without debug info"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));
llvm::cl::opt<bool> coverage_allow_empty("allow-empty",
    llvm::cl::desc("Accept a binary that exposes no functions at all (otherwise exit 2)"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(coverage_subcommand));

}   // namespace

int cmd_coverage() {
    const std::string artifact_path = coverage_artifact.getValue();
    const std::vector<std::string> binaries(coverage_binaries.begin(), coverage_binaries.end());
    const std::string &format = coverage_format;
    {
        if (format != "text" && format != "json") return usage_error("coverage --format must be text or json");
        if (binaries.empty()) return usage_error("coverage requires at least one --binary <path>");

        amc::ABIModule module;
        std::string error;
        if (!amc::load_module_source(artifact_path, module, error))
            return fail(read_error_category(error), "read_abix", error, artifact_path);
        if (!amc::validate(module, error))
            return fail(amc::ErrorCategory::VALIDATION, "validate", error, artifact_path);

        amc::query::SurfaceCoverageOptions options;
        options.use_dwarf = coverage_dwarf || coverage_layouts;
        options.use_pdb = coverage_pdb || coverage_layouts || !coverage_pdb_path.empty();
        options.pdb_path = coverage_pdb_path;
        options.verify_layouts = coverage_layouts;
        options.include_std = coverage_include_std;
        options.ignore.assign(coverage_ignore.begin(), coverage_ignore.end());

        std::vector<amc::query::SurfaceItem> surface;
        for (const std::string &binary : binaries) {
            if (!amc::query::collect_binary_surface(binary, options, surface, error))
                return fail(amc::ErrorCategory::IO, "coverage", error, binary);
        }

        amc::query::SurfaceCoverage report;
        report.artifact_path = artifact_path;
        report.binaries = binaries;
        report.dwarf_used = options.use_dwarf;
        report.pdb_used = options.use_pdb;
        report.strict = coverage_strict;
        report.allow_empty = coverage_allow_empty;
        if (!amc::query::compare_surface(module, surface, report, error))
            return fail(amc::ErrorCategory::INTERNAL, "coverage", error, artifact_path);

        if (options.verify_layouts) {
            std::vector<amc::query::LayoutType> layouts;
            for (const std::string &binary : binaries) {
                if (!amc::query::collect_binary_layouts(binary, options, layouts, error))
                    return fail(amc::ErrorCategory::IO, "coverage", error, binary);
            }
            if (!amc::query::compare_layouts(module, layouts, report, error))
                return fail(amc::ErrorCategory::INTERNAL, "coverage", error, artifact_path);
        }

        std::string output;
        if (format == "json")
            amc::query::surface_coverage_to_json(report, output);
        else
            amc::query::surface_coverage_to_text(report, output);
        fmt::print("{}", output);

        switch (report.result()) {
            case amc::query::CoverageStatus::COVERED:     return 0;
            case amc::query::CoverageStatus::DRIFT:       return 1;
            case amc::query::CoverageStatus::NO_EVIDENCE: return 2;
        }
        return 1;
    }
}

namespace {
const bool coverage_registered = amc::support::register_command_handler(
    amc::support::Command::COVERAGE, [](const std::filesystem::path &) { return cmd_coverage(); });
}   // namespace

}   // namespace skl::amc::cli

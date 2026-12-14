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
// Surface coverage gate: compare the exports a compiled binary actually carries
// with the surface an `.abix` artifact declares. `amc diff` can only compare two
// artifacts, so an undeclared export is invisible to it.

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

module skl.amc.cli:coverage;
import skl.amc.cli;
import :private_commandline;
import skl.amc.query;
import skl.amc.artifact;
import skl.amc.core;

using skl::amc::util::fail;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

std::string coverage_artifact;
std::vector<std::string> coverage_binaries;
std::string coverage_format = "text";
bool coverage_dwarf;
bool coverage_pdb;
std::string coverage_pdb_path;
bool coverage_layouts;
bool coverage_include_std;
std::vector<std::string> coverage_ignore;
bool coverage_strict;
bool coverage_allow_empty;

void apply(const cmd::ParsedArgs &args) {
    coverage_artifact = positional(args, 0);
    coverage_binaries = values(args, "binary");
    coverage_format = value(args, "format", "text");
    coverage_dwarf = flag(args, "dwarf");
    coverage_pdb = flag(args, "pdb");
    coverage_pdb_path = value(args, "pdb-path");
    coverage_layouts = flag(args, "layouts");
    coverage_include_std = flag(args, "include-std");
    coverage_ignore = values(args, "ignore");
    coverage_strict = flag(args, "strict");
    coverage_allow_empty = flag(args, "allow-empty");
}

}   // namespace

int cmd_coverage(const cmd::ParsedArgs &args) {
    apply(args);
    const std::string artifact_path = coverage_artifact;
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
        std::print("{}", output);

        switch (report.result()) {
            case amc::query::CoverageStatus::COVERED:     return 0;
            case amc::query::CoverageStatus::DRIFT:       return 1;
            case amc::query::CoverageStatus::NO_EVIDENCE: return 2;
        }
        return 1;
    }
}

cmd::App make_coverage_app() {
    cmd::App app("coverage");
    app.description("Report binary exports that an artifact does not declare")
        .arg(cmd::Arg("artifact").help("artifact to compare").required())
        .option(cmd::Option("binary")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .multiple()
                .help("Shared library, executable or archive to inspect (repeatable)"))
        .option(cmd::Option("format").values({"text", "json"}).help("Output format"))
        .option(cmd::Option("dwarf").help("Also read linkage-named functions from .debug_info (needs a -g build)"))
        .option(cmd::Option("pdb").help("Also read function symbols from the Windows PDB the image references"))
        .option(cmd::Option("pdb-path")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Read the PDB at this path instead of the one the image references (implies --pdb)"))
        .option(cmd::Option("layouts").help("Compare declared type layouts with debug info; implies --dwarf and --pdb"))
        .option(cmd::Option("include-std").help("Keep std:: / __gnu_cxx:: / __cxxabiv1:: symbols"))
        .option(cmd::Option("ignore").takes_value().multiple().help(
            "Ignore symbols containing this substring (repeatable)"))
        .option(cmd::Option("strict").help(
            "Also fail on declared-but-unobserved functions and, with --layouts, records without "
            "debug info"))
        .option(cmd::Option("allow-empty").help("Accept a binary that exposes no functions at all (otherwise exit 2)"))
        .action(cmd_coverage);
    return app;
}
}   // namespace skl::amc::cli

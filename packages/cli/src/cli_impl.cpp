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
module;
#include <cstddef>
#include <filesystem>
#include <format>
#include <print>
#include <string>
#include <string_view>

#include "SKL/AMC/Macros.h"

module skl.amc.cli;
import :private_commandline;
import skl.amc.compilation;
import skl.amc.core;

namespace fs = std::filesystem;
using skl::amc::util::g_error_format_invalid;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

// `--error-format` is the single authority for the error envelope, so it wins
// over `--format json` regardless of argument order.
void apply_error_format(std::string_view text) {
    amc::ErrorFormat format;
    if (amc::parse_error_format(text, format)) {
        amc::util::g_error_format = format;
        amc::util::g_error_format_explicit = true;
    } else {
        amc::util::g_error_format_invalid = true;
    }
}

// A command's JSON output implies a JSON error envelope unless the user
// explicitly selected `--error-format`.
void note_output_format(std::string_view text) {
    if (!amc::util::g_error_format_explicit && text == "json") amc::util::g_error_format = amc::ErrorFormat::JSON;
}

// The deepest command the words reached: a command's own `--format` implies the
// JSON error envelope, and only that level carries its value.
const cmd::ParsedArgs &deepest(const cmd::ParsedArgs &args) {
    const cmd::ParsedArgs *level = &args;
    while (const auto sub = level->subcommand())
        level = &sub->get();
    return *level;
}

// `--error-format` is read from the words themselves so that a parse error is
// already written in the format the user asked for.
void scan_error_format(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view word{argv[i]};
        if (word == "--error-format" && i + 1 < argc) {
            apply_error_format(argv[++i]);
        } else if (word.rfind("--error-format=", 0) == 0) {
            apply_error_format(word.substr(std::string_view("--error-format=").size()));
        }
    }
}

// `--agent-skill-doc` and `--list-skills` must answer even when the command's
// positional arguments are missing (`amc query --agent-skill-doc`), so they are
// answered before the parser enforces arity. `--help` keeps precedence.
std::optional<int> answer_skill_request(int argc, char **argv) {
    bool wants_doc = false;
    bool wants_list = false;
    bool wants_help = false;
    std::string topic;
    std::string named;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--agent-skill-doc") {
            wants_doc = true;
        } else if (arg == "--list-skills") {
            wants_list = true;
        } else if (arg.rfind("--skill=", 0) == 0) {
            named.assign(arg.substr(8));
        } else if (arg == "--skill" && i + 1 < argc) {
            named.assign(argv[++i]);
        } else if (arg == "--help" || arg == "-h") {
            wants_help = true;
        } else if (topic.empty() && !arg.empty() && arg.front() != '-') {
            if (amc::reflect::enum_value<Command>(arg, Command::NONE) != Command::NONE) topic.assign(arg);
        }
    }
    if (wants_help) return std::nullopt;
    if (!named.empty()) topic = named;
    if (!wants_doc && !wants_list && named.empty()) return std::nullopt;

    if (wants_list) {
        for (const amc::skills::Doc &doc : amc::skills::kDocs)
            std::print("{}\n", doc.name);
        return 0;
    }

    const std::string_view sheet = amc::skills::find(topic);
    if (sheet.empty()) {
        std::string available;
        for (const amc::skills::Doc &doc : amc::skills::kDocs) {
            if (!available.empty()) available += ", ";
            available += doc.name;
        }
        const std::string named_topic = topic.empty() ? std::string{"overview"} : topic;
        return usage_error("no skill sheet for `" + named_topic + "`; available: " + available);
    }
    std::print("{}", sheet);
    if (sheet.back() != '\n') std::print("\n");
    return 0;
}

// `build` lives in `amc.compilation`; its words are parsed here like every other
// command's, so the pipeline never sees `argv`.
cmd::App make_build_app(const fs::path &provider) {
    cmd::App app("build");
    app.description("Compile a .abic.toml configuration")
        .arg(cmd::Arg("config").help("configuration file"))
        .option(cmd::Option('c')
                .long_opt("config")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Configuration file"))
        .option(cmd::Option('B')
                .long_opt("build-dir")
                .takes_value()
                .value_hint(cmd::ValueHint::directory)
                .help("Build directory"))
        .option(cmd::Option("cache")
                .takes_value()
                .value_hint(cmd::ValueHint::directory)
                .help("Instantiation cache directory"))
        .option(cmd::Option("deps").takes_value().value_name("files").help("Comma-separated dependency files"))
        .action([provider](const cmd::ParsedArgs &args) {
            amc::compilation::BuildOptions options;
            options.config = value(args, "config");
            options.positional = positional(args, 0);
            options.build_dir = value(args, "build-dir");
            options.cache_dir = value(args, "cache");
            options.deps = value(args, "deps");
            return amc::compilation::build_command(provider, options);
        });
    return app;
}

int list_languages(const fs::path &executable_dir) {
    amc::compilation::ProviderManifest manifest;
    std::string manifest_error;
    if (!amc::compilation::load_provider_manifest(executable_dir, manifest, manifest_error))
        return util::fail(amc::ErrorCategory::CONFIG, "provider_manifest", manifest_error);
    for (const auto &entry : manifest.providers)
        std::print("{}\n", entry.language);
    return 0;
}

int describe_language(const std::string &language, const fs::path &executable_dir) {
    amc::compilation::ProviderManifest manifest;
    std::string manifest_error;
    if (!amc::compilation::load_provider_manifest(executable_dir, manifest, manifest_error))
        return util::fail(amc::ErrorCategory::CONFIG, "provider_manifest", manifest_error);
    if (const auto *entry = amc::compilation::find_provider_manifest(manifest, language)) {
        std::print("{}\n", amc::compilation::describe_provider(*entry));
        return 0;
    }
    std::string supported;
    for (const auto &entry : manifest.providers) {
        if (!supported.empty()) supported += ", ";
        supported += entry.language;
    }
    return usage_error("--describe-language expects one of: " + supported);
}

// What the root command does: the two provider queries, and the overview when
// no command was named.
int root_action(const cmd::ParsedArgs &args, const cmd::App &app, const fs::path &executable_dir) {
    if (flag(args, "list-languages")) return list_languages(executable_dir);
    if (const std::string language = value(args, "describe-language"); !language.empty())
        return describe_language(language, executable_dir);
    std::print("{}", app.help_text("amc"));
    return 2;
}

}   // namespace

int run(int argc, char **argv, const fs::path &executable_dir) {
    if (const std::optional<int> skill = answer_skill_request(argc, argv)) return *skill;
    scan_error_format(argc, argv);
    if (g_error_format_invalid) return usage_error("--error-format must be text or json");

    cmd::App app("amc");
    app.version(SKL_AMC_VERSION_STRING).description("AMC interface compiler");
    // One usage line per command, columns as wide as their labels.
    app.help_options({.layout = cmd::HelpLayout::compact});
    app.option(cmd::Option("error-format").values({"text", "json"}).global().help("Structured error envelope"));
    app.option(cmd::Option("list-languages").help("List the installed language providers"));
    app.option(cmd::Option("describe-language")
            .takes_value()
            .value_name("language")
            .help("Describe one installed language provider"));
    app.subcommand(make_build_app(executable_dir / "amc-cpp"));
    app.subcommand(make_bundle_app());
    app.subcommand(make_context_app());
    app.subcommand(make_diff_app(false));
    app.subcommand(make_diff_app(true));
    app.subcommand(make_adapter_app());
    app.subcommand(make_symbol_app(true));
    app.subcommand(make_symbol_app(false));
    app.subcommand(make_cache_app());
    app.subcommand(make_metadata_app());
    app.subcommand(make_plugin_app());
    app.subcommand(make_query_app());
    app.subcommand(make_inspect_app(false));
    app.subcommand(make_inspect_app(true));
    app.subcommand(make_coverage_app());
    app.subcommand(make_verify_app(executable_dir / "amc-cpp"));
    app.subcommand(make_target_app());
    app.subcommand(make_generate_app(executable_dir / "amc-cpp", false));
    app.subcommand(make_generate_app(executable_dir / "amc-cpp", true));
    app.subcommand(make_frontend_app(executable_dir / "amc-cpp"));
    // `amc completions <shell>` prints the adapter; the adapter asks this
    // binary (`__complete`), which answers from the tree above. Declared last,
    // so help lists it after the commands.
    app.completion();
    // The root keeps a pointer to itself so "no command" can print the same
    // overview the parser prints for `--help`.
    app.action([&app, &executable_dir](const cmd::ParsedArgs &args) { return root_action(args, app, executable_dir); });

    const auto parsed = app.parse(argc, argv);
    if (!parsed) {
        const auto &error = parsed.error();
        // Help and the version are the library's to print; a real usage error
        // goes through the AMC envelope so `--error-format json` applies.
        if (error.kind != cmd::ParseError::error) return 0;   // help and the version are already printed
        return usage_error(error.message);
    }
    const auto &args = *parsed;
    if (const auto format = deepest(args).value("format")) note_output_format(*format);
    return app.run(args);
}

}   // namespace skl::amc::cli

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

// AMOD-02: `amc plugin manifest <artifact>` turns the plugin policy into the
// C source ABIX's loader reads through `abix_plugin_query`. The policy lives in
// `<artifact>.meta` (or in the `.abic` file while AMOD-03 is still pending); the
// interface identities come from the artifact itself and the host artifact.
module;
#include "SKL/AMC/Macros.h"

#include "SKL/AMC/Private/Support/File.h"

#include <algorithm>
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <format>
#include <print>

#include <toml++/toml.h>

namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"

module skl.amc.cli;
import :private_commandline;
import skl.amc.core;
import skl.amc.compilation;
import skl.amc.plugin;

namespace fs = std::filesystem;

namespace skl::amc::cli {

namespace {

// Read `[plugin]` / `[[requires]]` / `[[provides]]` from `<artifact>.meta`.
bool read_plugin_meta(const fs::path &meta, amc::PluginPolicy &policy, std::string &error, std::string &detail) {
    toml::table document;
    try {
        document = toml::parse_file(meta.string());
    } catch (const toml::parse_error &parse_error) {
        error = "cannot parse plugin metadata: " + std::string(parse_error.description());
        detail = meta.string();
        return false;
    }
    if (!document["plugin"].as_table()) {
        error = "the sidecar has no [plugin] section; pass -c <config> for an artifact built without one";
        detail = meta.string();
        return false;
    }
    if (!amc::compilation::parse_plugin_policy(document, policy, error)) {
        detail = meta.string();
        return false;
    }
    return true;
}

bool read_plugin_config(const fs::path &config, const amc::ABIModule &module, amc::PluginPolicy &policy,
    std::string &error, std::string &detail) {
    toml::table document;
    try {
        document = toml::parse_file(config.string());
    } catch (const toml::parse_error &parse_error) {
        error = "cannot parse configuration: " + std::string(parse_error.description());
        detail = config.string();
        return false;
    }
    if (!amc::compilation::parse_plugin_policy(document, policy, error)) {
        detail = config.string();
        return false;
    }
    if (!policy.present) {
        error = "the configuration has no [plugin] section";
        detail = config.string();
        return false;
    }
    const std::string name = document["package"]["name"].value_or(std::string{});
    const std::string version = document["package"]["version"].value_or(std::string{});
    if (name != module.package_name || version != module.package_version) {
        error = std::format("the configuration describes {} {}, but the artifact is {} {}", name, version,
            module.package_name, module.package_version);
        detail = config.string();
        return false;
    }
    return true;
}

// `[plugin].host` was written relative to the `.abic` directory. The artifact
// usually lives under a build directory, so try both. An unresolvable path is
// only an error when the policy actually needs the host.
fs::path resolve_host(const fs::path &artifact, const std::string &host) {
    if (host.empty()) return {};
    const fs::path candidate(host);
    if (amc::support::is_regular_file(candidate.string())) return candidate;
    if (candidate.is_absolute()) return {};
    const fs::path beside_artifact = artifact.parent_path() / candidate;
    if (amc::support::is_regular_file(beside_artifact.string())) return beside_artifact;
    return {};
}

// The artifact's own section is authoritative; the sidecar and the `.abic`
// configuration are fallbacks for artifacts built before AMOD-03 or for a
// deliberate re-emit.
bool load_policy(const fs::path &artifact, const amc::ABIModule &module, const std::string &config_arg,
    amc::PluginPolicy &policy, std::string &error, std::string &detail) {
    if (!config_arg.empty()) return read_plugin_config(config_arg, module, policy, error, detail);
    if (module.plugin.present) {
        policy = module.plugin;
        return true;
    }
    return read_plugin_meta(fs::path(artifact.string() + ".meta"), policy, error, detail);
}

int cmd_plugin_manifest(const cmd::ParsedArgs &args) {
    const fs::path artifact = positional(args, 0);
    if (artifact.empty()) return usage_error("plugin manifest expects an artifact");
    const std::string config_arg = value(args, "config");
    const std::string host_arg = value(args, "host");
    const std::string output = value(args, "output");

    amc::ABIModule module;
    std::string error;
    if (!amc::read_abix(artifact.string(), module, error))
        return fail(read_error_category(error), "read_artifact", error, artifact.string());

    amc::PluginPolicy policy;
    std::string detail;
    if (!load_policy(artifact, module, config_arg, policy, error, detail))
        return fail(amc::ErrorCategory::CONFIG, "plugin_manifest", error, detail);
    module.plugin = std::move(policy);
    if (!amc::compilation::bind_plugin_interfaces(module.plugin, module, error))
        return fail(amc::ErrorCategory::VALIDATION, "plugin_manifest", error, artifact.string());

    fs::path host_path;
    if (!host_arg.empty())
        host_path = host_arg;
    else
        host_path = resolve_host(artifact, module.plugin.host);
    amc::ABIModule host_module;
    const amc::ABIModule *host = nullptr;
    if (!host_path.empty()) {
        if (!amc::read_abix(host_path.string(), host_module, error))
            return fail(read_error_category(error), "read_host", error, host_path.string());
        host = &host_module;
    } else if (!module.plugin.requirements.empty()) {
        return fail(amc::ErrorCategory::CONFIG, "plugin_manifest",
            "[[requires]] needs a readable host artifact; pass --host <artifact>", artifact.string());
    }

    std::string source;
    if (!amc::plugin::emit_plugin_manifest(module, host, source, error))
        return fail(amc::ErrorCategory::VALIDATION, "plugin_manifest", error, artifact.string());

    if (output.empty()) {
        std::print("{}", source);
        return 0;
    }
    if (auto err = amc::support::write_text_file(output, source))
        return fail(amc::ErrorCategory::IO, "plugin_manifest", "cannot write output", output,
            amc::support::error_message(std::move(err)));
    return 0;
}

struct LoadedArtifact {
    amc::ABIModule module;
    std::string path;
};

void add_warning(
    amc::diagnostics::DiagnosticList &diagnostics, const char *code, std::string message, const std::string &file) {
    diagnostics.push_back({amc::diagnostics::Severity::WARNING, code, "plugin", std::move(message), file, 0, 0});
}

std::string normalize_path(const fs::path &path) {
    std::error_code error;
    const fs::path canonical = fs::weakly_canonical(path, error);
    return (error ? path : canonical).string();
}

// Every `*.abix` under `--search-dir`. Directory iteration belongs to the CLI;
// the graph checker only sees loaded modules.
std::vector<std::string> collect_artifacts(
    const std::vector<std::string> &directories, amc::diagnostics::DiagnosticList &diagnostics) {
    std::vector<std::string> paths;
    std::set<std::string> seen;
    for (const auto &directory : directories) {
        std::error_code error;
        if (!fs::is_directory(directory, error)) {
            add_warning(diagnostics, "search_dir_missing", "cannot read --search-dir", directory);
            continue;
        }
        fs::recursive_directory_iterator iterator(directory, fs::directory_options::skip_permission_denied, error);
        const fs::recursive_directory_iterator end;
        for (; iterator != end; iterator.increment(error)) {
            if (error) {
                add_warning(diagnostics, "search_dir_missing", "cannot finish --search-dir scan: " + error.message(),
                    directory);
                break;
            }
            std::error_code status_error;
            if (!iterator->is_regular_file(status_error)) continue;
            if (iterator->path().extension() != ".abix") continue;
            const std::string path = normalize_path(iterator->path());
            if (seen.insert(path).second) paths.push_back(path);
        }
    }
    return paths;
}

// Text output keeps the machine code visible: a CI log without the ABIX
// `PluginError` name is hard to correlate with the loader's own diagnostic.
std::string diagnostics_text(const amc::diagnostics::DiagnosticList &diagnostics) {
    std::string output;
    for (const auto &diagnostic : diagnostics) {
        if (!diagnostic.file.empty()) {
            output += diagnostic.file;
            output += ": ";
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

int cmd_plugin_check(const cmd::ParsedArgs &args) {
    const fs::path artifact = positional(args, 0);
    if (artifact.empty()) return usage_error("plugin check expects an artifact");
    const std::string config_arg = value(args, "config");
    const std::string host_arg = value(args, "host");
    const std::string format = value(args, "format", "text");
    if (format != "text" && format != "diagnostics-json")
        return usage_error("plugin check --format must be text or diagnostics-json");

    amc::ABIModule module;
    std::string error;
    if (!amc::read_abix(artifact.string(), module, error))
        return fail(read_error_category(error), "read_artifact", error, artifact.string());

    std::string detail;
    if (!config_arg.empty()) {
        amc::PluginPolicy policy;
        if (!read_plugin_config(config_arg, module, policy, error, detail))
            return fail(amc::ErrorCategory::CONFIG, "plugin_check", error, detail);
        module.plugin = std::move(policy);
    } else if (!module.plugin.present) {
        const fs::path meta = fs::path(artifact.string() + ".meta");
        if (amc::support::is_regular_file(meta.string())) {
            amc::PluginPolicy policy;
            if (!read_plugin_meta(meta, policy, error, detail))
                return fail(amc::ErrorCategory::CONFIG, "plugin_check", error, detail);
            module.plugin = std::move(policy);
        }
    }
    if (module.plugin.present && !amc::compilation::bind_plugin_interfaces(module.plugin, module, error))
        return fail(amc::ErrorCategory::VALIDATION, "plugin_check", error, artifact.string());

    amc::plugin::PluginGraphOptions options;
    const std::string build_id_text = value(args, "build-id");
    if (!build_id_text.empty()) {
        if (!parse_hash128(build_id_text, options.build_id))
            return usage_error("--build-id expects 32 hexadecimal digits");
        options.has_build_id = true;
    }

    amc::diagnostics::DiagnosticList diagnostics;
    std::vector<std::string> paths = collect_artifacts(values(args, "search-dir"), diagnostics);

    fs::path host_path;
    if (!host_arg.empty())
        host_path = host_arg;
    else
        host_path = resolve_host(artifact, module.plugin.host);
    const std::string host_path_text = host_path.empty() ? std::string{} : normalize_path(host_path);
    if (!host_path_text.empty() && std::find(paths.begin(), paths.end(), host_path_text) == paths.end())
        paths.push_back(host_path_text);

    std::vector<LoadedArtifact> loaded;
    loaded.reserve(paths.size());
    for (const auto &path : paths) {
        LoadedArtifact entry;
        entry.path = path;
        if (amc::read_abix(path, entry.module, error)) {
            loaded.push_back(std::move(entry));
            continue;
        }
        if (path == host_path_text) return fail(read_error_category(error), "read_host", error, path);
        add_warning(diagnostics, "candidate_unreadable", "cannot read plugin candidate: " + error, path);
    }

    std::vector<amc::plugin::PluginArtifactRef> candidates;
    candidates.reserve(loaded.size());
    for (const auto &entry : loaded)
        candidates.push_back({&entry.module, entry.path});
    if (!host_path_text.empty())
        for (const auto &entry : loaded)
            if (entry.path == host_path_text) options.host = &entry.module;

    const bool ok = amc::plugin::check_plugin_graph(module, artifact.string(), candidates, options, diagnostics);
    if (format == "diagnostics-json")
        std::print("{}\n", amc::diagnostics::diagnostics_to_json(diagnostics));
    else
        std::print("{}", diagnostics_text(diagnostics));
    return ok ? 0 : 1;
}

}   // namespace

cmd::App make_plugin_app() {
    cmd::App app("plugin");
    app.description("Generate or check ABIX plugin manifests");
    cmd::App manifest("manifest");
    manifest.description("Emit a C translation unit that defines abix_plugin_query")
        .arg(cmd::Arg("artifact").help("artifact with a [plugin] policy").required())
        .option(cmd::Option('c')
                .long_opt("config")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Read [plugin] from the .abic when the sidecar has none"))
        .option(cmd::Option("host")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Host artifact supplying dependency name and interface identities"))
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Write the C source here (default: stdout)"))
        .action(cmd_plugin_manifest);
    app.subcommand(std::move(manifest));
    cmd::App check("check");
    check.description("Check the plugin graph before a host loads it")
        .arg(cmd::Arg("artifact").help("artifact with a [plugin] policy").required())
        .option(cmd::Option("search-dir")
                .takes_value()
                .value_hint(cmd::ValueHint::directory)
                .multiple()
                .help("Directory searched recursively for dependency artifacts (repeatable)"))
        .option(cmd::Option("host")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Host artifact; otherwise resolved from [plugin].host"))
        .option(cmd::Option("build-id").takes_value().value_name("hex").help("Required BuildID for t4 modules"))
        .option(cmd::Option('c')
                .long_opt("config")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Read [plugin] from the .abic instead of the artifact"))
        .option(cmd::Option("format").values({"text", "diagnostics-json"}).help("Diagnostic output format"))
        .action(cmd_plugin_check);
    app.subcommand(std::move(check));
    return app;
}

}   // namespace skl::amc::cli

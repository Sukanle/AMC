// AMOD-04: the build-time half of ABIX's plugin graph checks.
//
// The rules are the ones `PluginGraph` enforces at load time, moved into CI so a
// missing dependency, a version/ABI mismatch or a cycle fails before a host
// tries to install the module. The checker is a pure function over already-read
// artifacts; file discovery belongs to the CLI.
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

#include <string>
#include <string_view>

#include "SKL/ABIX/Plugin/Manifest.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "SKL/AMC/Macros.h"

module skl.amc.plugin;
import skl.amc.core;

namespace skl::amc::plugin {

namespace {

const char * const kStage = "plugin";

void report_error(
    amc::diagnostics::DiagnosticList &diagnostics, const char *code, std::string message, std::string_view file) {
    diagnostics.push_back(
        {amc::diagnostics::Severity::ERROR, code, kStage, std::move(message), std::string(file), 0, 0});
}

const InterfaceRecord *find_interface(const ABIModule &module, std::string_view name) {
    for (const auto &record : module.interfaces)
        if (record.name == name) return &record;
    return nullptr;
}

std::string file_name(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::string stem(std::string_view name) {
    if (name.size() > 5 && name.substr(name.size() - 5) == ".abix") name.remove_suffix(5);
    return std::string(name);
}

struct Seen {
    SemVer version;
    const ABIModule *module = nullptr;
    std::string path;
};

struct Resolved {
    const PluginArtifactRef *artifact = nullptr;
    const char *code = nullptr;   // set only for an ambiguous candidate set
    std::string message;
};

class Checker {
public:
    Checker(const ABIModule &root, const std::vector<PluginArtifactRef> &candidates, const PluginGraphOptions &options,
        amc::diagnostics::DiagnosticList &diagnostics)
        : root_(root)
        , candidates_(candidates)
        , options_(options)
        , diagnostics_(diagnostics) {}

    bool run(std::string_view root_path) {
        visit(root_, std::string(root_path), true);
        return !amc::diagnostics::has_errors(diagnostics_);
    }

private:
    Resolved resolve(const ABIModule &module, bool root) {
        if (root && options_.host != nullptr) {
            for (const auto &candidate : candidates_)
                if (candidate.module == options_.host) return {&candidate, nullptr, {}};
            return {};
        }
        const std::string hint = stem(file_name(module.plugin.host));
        Resolved result;
        for (const auto &candidate : candidates_) {
            if (candidate.module == nullptr || candidate.module == &module) continue;
            if (candidate.path == module.plugin.host) return {&candidate, nullptr, {}};
            if (candidate.module->package_name != hint) continue;
            if (result.artifact == nullptr) {
                result.artifact = &candidate;
                continue;
            }
            // More than one artifact answers to the same name: never guess.
            if (candidate.module->package_version == result.artifact->module->package_version) {
                result.code = "duplicate_module";
                result.message = "module " + hint + " is provided by more than one artifact";
            } else {
                result.code = "dependency_conflict";
                result.message = "module " + hint + " is provided with different versions";
            }
            result.artifact = nullptr;
            return result;
        }
        return result;
    }

    bool structure(const ABIModule &module, const std::string &path) {
        bool ok = true;
        if (module.package_name.empty()) {
            report_error(diagnostics_, "invalid_manifest", "plugin has no [package].name", path);
            ok = false;
        } else if (module.package_name.size() > ABIX_PLUGIN_MAX_NAME) {
            report_error(diagnostics_, "invalid_manifest", "plugin name exceeds 255 bytes", path);
            ok = false;
        }
        SemVer version{};
        std::string error;
        if (!parse_semver(module.package_version, version, error, "[package].version")) {
            report_error(diagnostics_, "invalid_manifest", error, path);
            ok = false;
        }
        if (module.plugin.tier != PluginTier::T3 && module.plugin.tier != PluginTier::T4) {
            report_error(diagnostics_, "invalid_manifest", "plugin policy has no valid tier", path);
            ok = false;
        }
        if (module.plugin.requirements.size() > ABIX_PLUGIN_MAX_DEPENDENCIES) {
            report_error(diagnostics_, "capacity_exceeded", "plugin declares more than 64 dependencies", path);
            ok = false;
        }
        if (module.plugin.provides.size() > ABIX_PLUGIN_MAX_CAPABILITIES) {
            report_error(diagnostics_, "capacity_exceeded", "plugin declares more than 256 capabilities", path);
            ok = false;
        }
        for (const auto &requirement : module.plugin.requirements)
            if (requirement.interface_name.empty() || requirement.interface_name.size() > ABIX_PLUGIN_MAX_NAME) {
                report_error(diagnostics_, "invalid_manifest", "requirement has an invalid interface name", path);
                ok = false;
            }
        for (const auto &capability : module.plugin.provides)
            if (capability.interface_name.empty() || capability.interface_name.size() > ABIX_PLUGIN_MAX_NAME) {
                report_error(diagnostics_, "invalid_manifest", "capability has an invalid interface name", path);
                ok = false;
            }
        if (module.plugin.tier == PluginTier::T4) {
            if (!module.plugin.has_host_build_id) {
                report_error(diagnostics_, "tier_mismatch", "a t4 plugin requires host_build_id", path);
                ok = false;
            } else if (options_.has_build_id && !(module.plugin.host_build_id == options_.build_id)) {
                report_error(diagnostics_, "tier_mismatch",
                    "the t4 build id does not match the host build id passed to --build-id", path);
                ok = false;
            }
        }
        return ok;
    }

    void visit(const ABIModule &module, const std::string &path, bool root) {
        if (module.plugin.present == false) {
            if (root) report_error(diagnostics_, "manifest_missing", "the artifact has no [plugin] policy", path);
            return;
        }
        if (!structure(module, path)) {
            // Structural errors make the version and dependency checks
            // unreliable; report what is provable and stop this branch.
            return;
        }
        if (std::find(visiting_.begin(), visiting_.end(), module.package_name) != visiting_.end()) {
            report_error(
                diagnostics_, "dependency_cycle", "plugin graph contains a cycle through " + module.package_name, path);
            return;
        }
        if (const auto found = seen_.find(module.package_name); found != seen_.end()) {
            SemVer version{};
            std::string ignored;
            parse_semver(module.package_version, version, ignored, "[package].version");
            if (!(found->second.version == version)) {
                report_error(diagnostics_, "dependency_conflict",
                    "module " + module.package_name + " is reached with two versions", path);
            } else if (found->second.module != &module) {
                report_error(diagnostics_, "duplicate_module",
                    "module " + module.package_name + " is provided by more than one artifact", path);
            }
            return;
        }

        SemVer version{};
        std::string version_error;
        parse_semver(module.package_version, version, version_error, "[package].version");
        seen_.emplace(module.package_name, Seen{version, &module, path});

        const Resolved resolved = resolve(module, root);
        if (resolved.artifact == nullptr) {
            if (resolved.code != nullptr) {
                report_error(diagnostics_, resolved.code, resolved.message, path);
                return;
            }
            if (!module.plugin.requirements.empty()) {
                report_error(diagnostics_, "dependency_missing",
                    "cannot resolve host artifact '" + stem(file_name(module.plugin.host)) + "'", path);
                return;
            }
        }
        const PluginArtifactRef *host = resolved.artifact;

        for (const auto &capability : module.plugin.provides) {
            const InterfaceRecord *local = find_interface(module, capability.interface_name);
            if (local == nullptr) {
                report_error(diagnostics_, "invalid_manifest",
                    "capability " + capability.interface_name + " is not defined by this artifact", path);
                continue;
            }
            if (host == nullptr) continue;
            const InterfaceRecord *remote = find_interface(*host->module, capability.interface_name);
            if (remote != nullptr && !(remote->id == local->id)) {
                report_error(diagnostics_, "invalid_manifest",
                    "capability " + capability.interface_name + " has the host's name but a different contract", path);
            }
        }

        if (host == nullptr) return;
        const ABIModule &dependency = *host->module;
        if (!check_dependency(module, dependency, path)) return;

        visiting_.push_back(module.package_name);
        visit(dependency, host->path, false);
        visiting_.pop_back();
    }

    bool check_dependency(const ABIModule &module, const ABIModule &host, const std::string &path) {
        bool ok = true;
        SemVer host_version{};
        std::string error;
        if (!parse_semver(host.package_version, host_version, error, "host [package].version")) {
            report_error(
                diagnostics_, "version_mismatch", "host " + host.package_name + " has a non-semver version", path);
            return false;
        }
        SemVer minimum{};
        SemVer maximum{};
        bool any_version = true;
        bool have_pin = false;
        Hash128 pin{};
        for (const auto &requirement : module.plugin.requirements) {
            if (find_interface(host, requirement.interface_name) == nullptr) {
                report_error(diagnostics_, "invalid_manifest",
                    "required interface " + requirement.interface_name + " is not provided by " + host.package_name,
                    path);
                ok = false;
            }
            if (minimum < requirement.min_version) minimum = requirement.min_version;
            if (!requirement.any_version) {
                if (any_version || requirement.max_version < maximum) maximum = requirement.max_version;
                any_version = false;
            }
            if (requirement.pinned) {
                if (have_pin && !(pin == requirement.abi_hash)) {
                    report_error(diagnostics_, "dependency_conflict",
                        "conflicting abi_hash pins target " + host.package_name, path);
                    ok = false;
                }
                pin = requirement.abi_hash;
                have_pin = true;
            }
        }
        if (!any_version && maximum < minimum) {
            report_error(diagnostics_, "dependency_conflict",
                "module-version ranges do not intersect for " + host.package_name, path);
            return false;
        }
        if (host_version < minimum || (!any_version && maximum < host_version)) {
            report_error(diagnostics_, "version_mismatch",
                "host " + host.package_name + " " + host.package_version + " is outside the required range", path);
            ok = false;
        }
        if (have_pin && !(abi_hash(host) == pin)) {
            report_error(diagnostics_, "abi_mismatch",
                "host " + host.package_name + " abi_hash does not match the pinned value", path);
            ok = false;
        }
        return ok;
    }

    const ABIModule &root_;
    std::string root_path_;
    const std::vector<PluginArtifactRef> &candidates_;
    const PluginGraphOptions &options_;
    amc::diagnostics::DiagnosticList &diagnostics_;
    std::map<std::string, Seen> seen_;
    std::vector<std::string> visiting_;
};

}   // namespace

bool check_plugin_graph(const ABIModule &root, std::string_view root_path,
    const std::vector<PluginArtifactRef> &candidates, const PluginGraphOptions &options,
    diagnostics::DiagnosticList &diagnostics) {
    Checker checker(root, candidates, options, diagnostics);
    return checker.run(root_path);
}

}   // namespace skl::amc::plugin

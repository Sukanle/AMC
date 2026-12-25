// AMOD-02: emit `abix_plugin_query` from the parsed plugin policy.
//
// The generated source is C, not C++: a plugin manifest is a wire object read
// by ABIX's loader, and the ABIX header is the contract. It carries no AMC
// type and no AMC header other than the fixed-layout extension record.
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

#include "SKL/ABIX/Plugin/Manifest.h"
#include "SKL/AMC/Plugin/Extension.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string_view>
#include <utility>
#include <vector>

namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "SKL/AMC/Macros.h"

module skl.amc.plugin;
import skl.amc.core;
import skl.amc.artifact;

namespace skl::amc::plugin {

namespace {

// Wire limits come from the ABIX header, not from a copy in AMC.
static_assert(AMC_PLUGIN_EXTENSION_VERSION == 1U);
static_assert(ABIX_PLUGIN_MANIFEST_VERSION == 1U);

bool parse_semver_impl(std::string_view text, SemVer &version, std::string &error, const char *field) {
    version = {};
    uint32_t *parts[] = {&version.major, &version.minor, &version.patch};
    size_t part = 0;
    size_t digits = 0;
    for (const char c : text) {
        if (c == '.') {
            if (digits == 0 || ++part >= 3) {
                error = std::string(field) + " must be a semver triple: " + std::string(text);
                return false;
            }
            digits = 0;
            continue;
        }
        if (c < '0' || c > '9') {
            error = std::string(field) + " must be a semver triple: " + std::string(text);
            return false;
        }
        if (digits == 1 && *parts[part] == 0) {
            error = std::string(field) + " has a leading zero: " + std::string(text);
            return false;
        }
        const uint64_t next = static_cast<uint64_t>(*parts[part]) * 10 + static_cast<uint64_t>(c - '0');
        if (next > UINT32_MAX) {
            error = std::string(field) + " is out of range: " + std::string(text);
            return false;
        }
        *parts[part] = static_cast<uint32_t>(next);
        ++digits;
    }
    if (part != 2 || digits == 0) {
        error = std::string(field) + " must be a semver triple: " + std::string(text);
        return false;
    }
    return true;
}

const InterfaceRecord *find_interface(const ABIModule &module, std::string_view name) {
    for (const auto &record : module.interfaces)
        if (record.name == name) return &record;
    return nullptr;
}

// A C string literal. Octal escapes are always three digits, so a following
// digit cannot be absorbed into the escape.
std::string c_string(std::string_view text) {
    std::string out{"\""};
    for (const unsigned char c : text) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c >= 0X20 && c < 0X7F) {
            out.push_back(static_cast<char>(c));
        } else {
            out += std::format("\\{:03o}", static_cast<unsigned>(c));
        }
    }
    out.push_back('"');
    return out;
}

std::string hex128(Hash128 value) { return std::format("{{0X{:016X}ULL, 0X{:016X}ULL}}", value.lo, value.hi); }

std::array<uint8_t, 16> wire_bytes(Hash128 value) {
    std::array<uint8_t, 16> bytes{};
    for (int i = 0; i < 8; ++i) {
        bytes[static_cast<size_t>(i)] = static_cast<uint8_t>(value.lo >> (i * 8));
        bytes[static_cast<size_t>(i) + 8] = static_cast<uint8_t>(value.hi >> (i * 8));
    }
    return bytes;
}

std::string byte_array(const std::array<uint8_t, 16> &bytes) {
    std::string out{"{"};
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (i != 0) out += ", ";
        out += std::format("0X{:02X}", static_cast<unsigned>(bytes[i]));
    }
    out.push_back('}');
    return out;
}

struct Dependency {
    std::string name;
    SemVer minimum{};
    SemVer maximum{};
    bool any_version = true;
    Hash128 abi_hash{};
};

bool build_dependency(const ABIModule &module, const ABIModule &host, Dependency &dependency, std::string &error) {
    if (host.package_name.empty()) {
        error = "the host artifact has no [package].name";
        return false;
    }
    if (host.package_name.size() > ABIX_PLUGIN_MAX_NAME) {
        error = "the host package name exceeds 255 bytes";
        return false;
    }
    SemVer host_version{};
    if (!parse_semver(host.package_version, host_version, error, "host [package].version")) return false;

    dependency.name = host.package_name;
    dependency.minimum = {};
    dependency.maximum = {};
    dependency.any_version = true;
    dependency.abi_hash = {};
    bool have_pin = false;
    bool have_max = false;
    for (const auto &requirement : module.plugin.requirements) {
        if (find_interface(host, requirement.interface_name) == nullptr) {
            error = "[[requires]] names an interface the host does not declare: " + requirement.interface_name;
            return false;
        }
        // All requirements target the one host module, so their module-version
        // ranges intersect. An empty intersection cannot be satisfied.
        if (dependency.minimum < requirement.min_version) dependency.minimum = requirement.min_version;
        if (!requirement.any_version) {
            if (!have_max || requirement.max_version < dependency.maximum) dependency.maximum = requirement.max_version;
            have_max = true;
        }
        if (requirement.pinned) {
            if (have_pin && !(requirement.abi_hash == dependency.abi_hash)) {
                error = "[[requires]] pins conflicting abi_hash values for the same host";
                return false;
            }
            dependency.abi_hash = requirement.abi_hash;
            have_pin = true;
        }
    }
    dependency.any_version = !have_max;
    if (have_max && dependency.maximum < dependency.minimum) {
        error = "[[requires]] module-version ranges for the host do not intersect";
        return false;
    }
    if (host_version < dependency.minimum || (!dependency.any_version && dependency.maximum < host_version)) {
        error = std::format("host {} {} is outside the required module range", host.package_name, host.package_version);
        return false;
    }
    if (have_pin) {
        const Hash128 host_hash = abi_hash(host);
        if (!(host_hash == dependency.abi_hash)) {
            error = std::format("host {} abi_hash does not match the pinned [[requires]].abi_hash", host.package_name);
            return false;
        }
    }
    return true;
}

struct Capability {
    Hash128 id{};
    uint32_t version = 0;
};

bool build_capability(const ABIModule &module, const ABIModule *host, const PluginCapability &entry,
    Capability &capability, std::string &error) {
    const InterfaceRecord *local = find_interface(module, entry.interface_name);
    if (local == nullptr) {
        error = "[[provides]] names an interface this artifact does not define: " + entry.interface_name;
        return false;
    }
    capability.id = local->id;
    capability.version = local->version;
    if (host == nullptr) return true;
    // A shared interface keeps the host's identity. If the names match but the
    // contracts do not, the module has drifted: report it instead of emitting a
    // capability the host graph can never satisfy.
    const InterfaceRecord *remote = find_interface(*host, entry.interface_name);
    if (remote == nullptr) return true;
    if (!(remote->id == local->id)) {
        error = "[[provides]] interface "
              + entry.interface_name
              + " has the host's name but a different contract; use [[implements]].interface_ref (AMOD-05)";
        return false;
    }
    capability.id = remote->id;
    capability.version = remote->version;
    return true;
}

}   // namespace

bool parse_semver(std::string_view text, SemVer &version, std::string &error, const char *field) {
    return parse_semver_impl(text, version, error, field);
}

bool emit_plugin_manifest(const ABIModule &module, const ABIModule *host, std::string &source, std::string &error) {
    source.clear();
    error.clear();
    if (!module.plugin.present) {
        error = "the artifact has no [plugin] policy; nothing to emit";
        return false;
    }
    if (module.package_name.empty()) {
        error = "the artifact has no [package].name";
        return false;
    }
    if (module.package_name.size() > ABIX_PLUGIN_MAX_NAME) {
        error = "the package name exceeds 255 bytes";
        return false;
    }
    SemVer version{};
    if (!parse_semver(module.package_version, version, error, "[package].version")) return false;

    std::vector<Dependency> dependencies;
    if (!module.plugin.requirements.empty()) {
        if (host == nullptr) {
            error = "[[requires]] needs a host artifact to resolve the dependency name and version range";
            return false;
        }
        Dependency dependency;
        if (!build_dependency(module, *host, dependency, error)) return false;
        dependencies.push_back(std::move(dependency));
    }

    std::vector<Capability> capabilities;
    for (const auto &entry : module.plugin.provides) {
        Capability capability;
        if (!build_capability(module, host, entry, capability, error)) return false;
        capabilities.push_back(capability);
    }

    std::string out = std::format(
        "/* Generated by AMC {} from {} {}. Do not edit. */\n"
        "#include <stddef.h>\n"
        "#include \"SKL/ABIX/Plugin/Manifest.h\"\n"
        "#include \"SKL/AMC/Plugin/Extension.h\"\n\n",
        SKL_AMC_VERSION_STRING, module.package_name, module.package_version);

    if (dependencies.empty()) {
        out += "static const abix_plugin_dependency *const amc_dependencies = NULL;\n";
    } else {
        out += "static const abix_plugin_dependency amc_dependencies[] = {\n";
        for (const auto &dependency : dependencies) {
            std::string flags = "ABIX_DEP_REQUIRED";
            if (dependency.any_version) flags += " | ABIX_DEP_ANY_VERSION";
            out += std::format("    {{{}, {{{}, {}, {}, 0}}, {{{}, {}, {}, 0}}, {}, {}, 0}},\n",
                c_string(dependency.name), dependency.minimum.major, dependency.minimum.minor, dependency.minimum.patch,
                dependency.maximum.major, dependency.maximum.minor, dependency.maximum.patch,
                hex128(dependency.abi_hash), flags);
        }
        out += "};\n";
    }
    if (capabilities.empty()) {
        out += "static const abix_plugin_capability *const amc_capabilities = NULL;\n";
    } else {
        out += "static const abix_plugin_capability amc_capabilities[] = {\n";
        for (const auto &capability : capabilities)
            out += std::format("    {{{}, {}U, 0U}},\n", hex128(capability.id), capability.version);
        out += "};\n";
    }

    const std::array<uint8_t, 16> build_id =
        wire_bytes(module.plugin.has_host_build_id ? module.plugin.host_build_id : Hash128{});
    const std::array<uint8_t, 16> layout_id{};
    out += std::format(
        "\nstatic const amc_plugin_extension amc_extension = {{\n"
        "    AMC_PLUGIN_EXTENSION_VERSION,\n"
        "    {}U,\n"
        "    {},\n"
        "    {},\n"
        "    0U,\n"
        "}};\n\n",
        static_cast<uint32_t>(module.plugin.tier), byte_array(build_id), byte_array(layout_id));
    out += std::format(
        "static const abix_plugin_manifest manifest = {{\n"
        "    ABIX_PLUGIN_MANIFEST_VERSION,\n"
        "    0U,\n"
        "    {},\n"
        "    {{{}, {}, {}, 0}},\n"
        "    amc_dependencies,\n"
        "    {}U,\n"
        "    {}U,\n"
        "    amc_capabilities,\n"
        "    &amc_extension,\n"
        "    1U,\n"
        "    0U,\n"
        "}};\n\n"
        "ABIX_DEFINE_PLUGIN_QUERY(&manifest)\n",
        c_string(module.package_name), version.major, version.minor, version.patch,
        static_cast<uint32_t>(dependencies.size()), static_cast<uint32_t>(capabilities.size()));

    // F3: a published plugin also carries its ABIX Metadata Region (including
    // the C ABI export table), so a runtime loader can resolve exports by
    // signature hash without a separate metadata file. The region is emitted
    // into the platform metadata section, matching generated/abix/metadata.c.
    amc::MetadataOptions metadata_options;
    std::vector<uint8_t> metadata_region;
    if (!amc::build_metadata_region(module, metadata_options, metadata_region, error)) return false;
    const uint32_t region_size = static_cast<uint32_t>(metadata_region.size());
    out +=
        "\n/* Embedded ABIX Metadata Region (including C ABI export table v1). */\n"
        "#if defined(__APPLE__)\n"
        "#  define AMC_PLUGIN_METADATA_SECTION __attribute__((used, section(\"__DATA,__abix_metadata\"), "
        "aligned(8)))\n"
        "#elif defined(_WIN32) && defined(_MSC_VER)\n"
        "#  pragma section(\".abix\", read)\n"
        "#  define AMC_PLUGIN_METADATA_SECTION __declspec(allocate(\".abix\"))\n"
        "#elif defined(_WIN32)\n"
        "#  define AMC_PLUGIN_METADATA_SECTION __attribute__((used, section(\".abix\"), aligned(8)))\n"
        "#else\n"
        "#  define AMC_PLUGIN_METADATA_SECTION __attribute__((used, section(\".abix.metadata\"), aligned(8)))\n"
        "#endif\n"
        "AMC_PLUGIN_METADATA_SECTION\n"
        "#if defined(__cplusplus)\nextern \"C\"\n#endif\n"
        "const unsigned char amc_plugin_metadata_region[] = {\n";
    out += std::format(
        "#if defined(_WIN32)\n"
        "    0x41,0x42,0x49,0x58, 0x01,0x00, 0x18,0x00, 0x00,0x00,0x00,0x00,\n"
        "    0x18,0x00,0x00,0x00, 0x{:02x},0x{:02x},0x{:02x},0x{:02x}, 0x00,0x00,0x00,0x00,\n"
        "#endif\n",
        region_size & 0XFF, (region_size >> 8) & 0XFF, (region_size >> 16) & 0XFF, (region_size >> 24) & 0XFF);
    for (size_t i = 0; i < metadata_region.size(); ++i) {
        if (i % 12 == 0) out += "    ";
        out += std::format("0x{:02x},", metadata_region[i]);
        if (i % 12 == 11 || i + 1 == metadata_region.size()) out += "\n";
    }
    out +=
        "};\n"
        "#if defined(_WIN32) && defined(_MSC_VER)\n"
        "#  pragma comment(linker, \"/INCLUDE:amc_plugin_metadata_region\")\n"
        "#endif\n";

    source = std::move(out);
    return true;
}

}   // namespace skl::amc::plugin

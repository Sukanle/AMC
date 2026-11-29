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
#include "SKL/AMC/Query/Coverage.h"

#include "SKL/AMC/Util/Json.h"

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/DebugInfo/DWARF/DWARFContext.h>
#include <llvm/Demangle/Demangle.h>
#include <llvm/Object/Archive.h>
#include <llvm/Object/Binary.h>
#include <llvm/Object/ELFObjectFile.h>
#include <llvm/Object/ObjectFile.h>
#include <llvm/Support/Error.h>

#include <algorithm>
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace skl::amc::query {
namespace {

using llvm::object::Archive;
using llvm::object::Binary;
using llvm::object::ELFObjectFileBase;
using llvm::object::ObjectFile;
using llvm::object::SymbolRef;

// Linker/runtime plumbing that every shared object exports and that is never
// part of a declared ABI surface.
constexpr std::string_view boilerplate_raw[] = {
    "_init",
    "_fini",
    "__gmon_start__",
    "_ITM_",
    "__cxa_",
    "_Unwind_",
    "__tls_get_addr",
    "__bss_start",
    "_edata",
    "_end",
    "_DYNAMIC",
    "_GLOBAL_OFFSET_TABLE_",
};

constexpr std::string_view type_evidence_prefix[] = {
    "vtable for ",
    "VTT for ",
    "typeinfo for ",
    "typeinfo name for ",
    "construction vtable for ",
};

constexpr std::string_view thunk_prefix[] = {
    "non-virtual thunk to ",
    "virtual thunk to ",
};

bool starts_with(std::string_view value, std::string_view prefix) {
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

template<std::size_t N>
bool starts_with_any(std::string_view value, const std::string_view (&prefixes)[N]) {
    for (std::string_view prefix : prefixes)
        if (starts_with(value, prefix)) return true;
    return false;
}

bool has_suffix(std::string_view value, std::string_view suffix) {
    return value.size() > suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Cuts a demangled symbol at its top-level parameter list. Walking from the end
// keeps `operator()` working: the last balanced `(...)` is the parameters.
std::string strip_parameters(std::string text) {
    static constexpr std::string_view qualifiers[] = {" const", " volatile", " noexcept", " &", " &&"};
    for (bool changed = true; changed;) {
        changed = false;
        for (std::string_view qualifier : qualifiers) {
            if (has_suffix(text, qualifier)) {
                text.resize(text.size() - qualifier.size());
                changed = true;
            }
        }
    }
    if (text.empty() || text.back() != ')') return text;
    int depth = 0;
    for (std::size_t i = text.size(); i-- > 0;) {
        if (text[i] == ')') {
            ++depth;
        } else if (text[i] == '(') {
            if (--depth != 0) continue;
            std::size_t cut = i;
            while (cut > 0 && text[cut - 1] == ' ')
                --cut;
            return text.substr(0, cut);
        }
    }
    return text;
}

bool is_std_name(std::string_view name) {
    return starts_with(name, "std::")
        || starts_with(name, "__gnu_cxx::")
        || starts_with(name, "__cxxabiv1::")
        || starts_with(name, "__gnu_internal::");
}

bool is_operator_new_or_delete(std::string_view name) {
    return starts_with(name, "operator new") || starts_with(name, "operator delete");
}

bool ignored(const SurfaceCoverageOptions &options, std::string_view symbol, std::string_view name) {
    for (const std::string &pattern : options.ignore) {
        if (pattern.empty()) continue;
        if (symbol.find(pattern) != std::string_view::npos || name.find(pattern) != std::string_view::npos) return true;
    }
    return false;
}

struct Classified {
    bool skip = true;
    SurfaceKind kind = SurfaceKind::FUNCTION;
    std::string name;
};

Classified classify(std::string_view demangled, SymbolRef::Type type) {
    Classified result;
    for (std::string_view prefix : type_evidence_prefix) {
        if (!starts_with(demangled, prefix)) continue;
        std::string_view rest = demangled.substr(prefix.size());
        // `construction vtable for Foo-in-Bar` names the object type first.
        const std::size_t in = rest.rfind("-in-");
        result.skip = false;
        result.kind = SurfaceKind::TYPE;
        result.name = std::string(in == std::string_view::npos ? rest : rest.substr(0, in));
        return result;
    }
    if (starts_with(demangled, "guard variable for ")) return result;

    std::string_view name = demangled;
    for (std::string_view prefix : thunk_prefix) {
        if (!starts_with(name, prefix)) continue;
        name = name.substr(prefix.size());
        break;
    }

    result.name = strip_parameters(std::string(name));
    if (result.name.empty()) return result;
    if (type == SymbolRef::ST_Function) {
        result.skip = false;
        result.kind = SurfaceKind::FUNCTION;
        return result;
    }
    if (type == SymbolRef::ST_Data) return result;   // variables are not modelled
    // ST_Unknown / ST_Other: classify by shape. A parameter list means a
    // function; anything else would be a data symbol we do not model.
    if (name.find('(') != std::string_view::npos) {
        result.skip = false;
        result.kind = SurfaceKind::FUNCTION;
    }
    return result;
}

class SurfaceCollector {
public:
    SurfaceCollector(const std::string &path, const SurfaceCoverageOptions &options, std::vector<SurfaceItem> &items)
        : _path(path)
        , _options(options)
        , _items(items) {}

    void collect(const ObjectFile &object) {
        if (const auto *elf = llvm::dyn_cast<ELFObjectFileBase>(&object)) {
            // `.dynsym` is exactly the set `dlsym` can observe. A relocatable
            // object has no dynamic table, so fall back to `.symtab` there.
            const auto dynamic = elf->getDynamicSymbolIterators();
            if (!dynamic.empty()) {
                for (const llvm::object::ELFSymbolRef &symbol : dynamic)
                    add(symbol, /*dynamic=*/true);
            } else {
                for (const SymbolRef &symbol : object.symbols())
                    add(symbol, /*dynamic=*/false);
            }
        } else {
            // Mach-O / COFF: fall back to the symbol table and keep the entries
            // that are exported or global.
            for (const SymbolRef &symbol : object.symbols())
                add(symbol, /*dynamic=*/false);
        }
        if (_options.use_dwarf) collect_dwarf(object);
    }

private:
    void add(const SymbolRef &symbol, bool dynamic) {
        auto flags_or = symbol.getFlags();
        if (!flags_or) {
            llvm::consumeError(flags_or.takeError());
            return;
        }
        const unsigned flags = *flags_or;
        if (flags & SymbolRef::SF_Undefined) return;
        if (flags & SymbolRef::SF_Hidden) return;
        const bool exported = (flags & SymbolRef::SF_Exported) != 0
                           || (dynamic == false && (flags & (SymbolRef::SF_Global | SymbolRef::SF_Weak)) != 0);
        if (!exported) return;

        auto type_or = symbol.getType();
        if (!type_or) {
            llvm::consumeError(type_or.takeError());
            return;
        }
        const SymbolRef::Type type = *type_or;
        if (type == SymbolRef::ST_File || type == SymbolRef::ST_Debug) return;

        auto name_or = symbol.getName();
        if (!name_or) {
            llvm::consumeError(name_or.takeError());
            return;
        }
        const std::string raw = name_or->str();
        if (raw.empty() || starts_with_any(raw, boilerplate_raw)) return;

        const std::string demangled = llvm::demangle(raw);
        if (starts_with_any(demangled, boilerplate_raw)) return;
        if (is_operator_new_or_delete(demangled)) return;

        Classified classified = classify(demangled, type);
        if (classified.skip) return;
        if (!_options.include_std && is_std_name(classified.name)) return;
        if (ignored(_options, raw, demangled)) return;
        push(classified.kind, raw, std::move(classified.name), _path);
    }

    // `.debug_info` keeps linkage names for functions the dynamic symbol table
    // does not expose (hidden visibility, static archives, -fvisibility=hidden).
    void collect_dwarf(const ObjectFile &object) {
        auto context = llvm::DWARFContext::create(
            object, llvm::DWARFContext::ProcessDebugRelocations::Process,
            /*LoadedObjectInfo=*/nullptr, /*DWPName=*/{},
            [](llvm::Error error) { llvm::consumeError(std::move(error)); },
            [](llvm::Error error) { llvm::consumeError(std::move(error)); });
        if (!context) return;
        const std::string origin = _path + ":dwarf";
        for (const std::unique_ptr<llvm::DWARFUnit> &unit_holder : context->compile_units()) {
            llvm::DWARFUnit *unit = unit_holder.get();
            if (unit == nullptr) continue;
            for (const llvm::DWARFDebugInfoEntry &entry : unit->dies()) {
                const llvm::DWARFDie die(unit, &entry);
                if (die.getTag() != llvm::dwarf::DW_TAG_subprogram) continue;
                // A declaration DIE describes the header, not a symbol in this
                // binary.
                if (die.find(llvm::dwarf::DW_AT_declaration)) continue;
                const char *linkage = die.getLinkageName();
                if (linkage == nullptr || *linkage == '\0') continue;
                const std::string raw = linkage;
                const std::string demangled = llvm::demangle(raw);
                if (is_operator_new_or_delete(demangled)) continue;
                Classified classified = classify(demangled, SymbolRef::ST_Function);
                if (classified.skip) continue;
                if (!_options.include_std && is_std_name(classified.name)) continue;
                if (ignored(_options, raw, demangled)) continue;
                push(classified.kind, raw, std::move(classified.name), origin);
            }
        }
    }

    void push(SurfaceKind kind, std::string symbol, std::string name, const std::string &origin) {
        // One entry per (kind, symbol); several binaries may export the same
        // symbol, and a mangled symbol may also appear in DWARF.
        const std::string key = std::string(surface_kind_name(kind)) + '\0' + symbol;
        if (!_seen.insert(key).second) return;
        SurfaceItem item;
        item.kind = kind;
        item.symbol = std::move(symbol);
        item.name = std::move(name);
        item.origin = origin;
        _items.push_back(std::move(item));
    }

    const std::string &_path;
    const SurfaceCoverageOptions &_options;
    std::vector<SurfaceItem> &_items;
    std::unordered_set<std::string> _seen;
};

bool collect_archive(Archive &archive, const SurfaceCoverageOptions &options, std::vector<SurfaceItem> &items,
    const std::string &path, std::string &error) {
    llvm::Error children_error = llvm::Error::success();
    for (const Archive::Child &child : archive.children(children_error)) {
        auto binary_or = child.getAsBinary();
        if (!binary_or) {
            llvm::consumeError(binary_or.takeError());
            continue;   // non-object members (index, metadata) are not ABI entries
        }
        if (const auto *object = llvm::dyn_cast<ObjectFile>(binary_or->get())) {
            SurfaceCollector collector(path, options, items);
            collector.collect(*object);
        }
    }
    if (children_error) {
        error = "cannot read archive: " + llvm::toString(std::move(children_error));
        return false;
    }
    return true;
}

using util::indent;
using util::json_string;

void write_items(std::string &output, const std::vector<SurfaceItem> &items, unsigned depth) {
    if (items.empty()) {
        output += "[]";
        return;
    }
    output += "[\n";
    for (std::size_t i = 0; i < items.size(); ++i) {
        indent(output, depth + 1);
        output += "{\"name\": ";
        json_string(output, items[i].name);
        if (!items[i].symbol.empty() && items[i].symbol != items[i].name) {
            output += ", \"symbol\": ";
            json_string(output, items[i].symbol);
        }
        output += ", \"origin\": ";
        json_string(output, items[i].origin);
        output += i + 1 == items.size() ? "}\n" : "},\n";
    }
    indent(output, depth);
    output += "]";
}

void write_count(std::string &output, const char *key, std::size_t value, bool last) {
    indent(output, 2);
    output += "\"";
    output += key;
    output += "\": ";
    output += std::to_string(value);
    output += last ? "\n" : ",\n";
}

}   // namespace

const char *surface_kind_name(SurfaceKind kind) noexcept {
    switch (kind) {
        case SurfaceKind::FUNCTION: return "function";
        case SurfaceKind::TYPE:     return "type";
    }
    return "unknown";
}

bool collect_binary_surface(const std::string &path, const SurfaceCoverageOptions &options,
    std::vector<SurfaceItem> &items, std::string &error) {
    error.clear();
    auto binary_or = llvm::object::createBinary(path);
    if (!binary_or) {
        error = path + ": " + llvm::toString(binary_or.takeError());
        return false;
    }
    Binary *binary = binary_or->getBinary();
    if (auto *object = llvm::dyn_cast<ObjectFile>(binary)) {
        SurfaceCollector collector(path, options, items);
        collector.collect(*object);
        return true;
    }
    if (auto *archive = llvm::dyn_cast<Archive>(binary)) return collect_archive(*archive, options, items, path, error);
    error = path + ": not an object file or archive";
    return false;
}

bool compare_surface(
    const ABIModule &module, const std::vector<SurfaceItem> &binary, SurfaceCoverage &report, std::string &error) {
    error.clear();
    report.declared_functions = module.functions.size();
    report.declared_types = module.types.size();

    std::unordered_set<std::string> declared_functions;
    declared_functions.reserve(module.functions.size() * 2 + 1);
    for (const Function &function : module.functions) {
        if (!function.symbol.empty()) declared_functions.insert(function.symbol);
        declared_functions.insert(function.name);
    }
    std::unordered_set<std::string> declared_types;
    declared_types.reserve(module.types.size() + 1);
    for (const Type &type : module.types)
        declared_types.insert(type.name);

    // A declared type implies its members: `ns::Foo::bar` is covered when
    // `ns::Foo` is declared, and so is a constructor/destructor variant.
    const auto covered_by_declared_type = [&declared_types](const std::string &name) {
        std::size_t separator = name.rfind("::");
        while (separator != std::string::npos) {
            if (declared_types.count(name.substr(0, separator)) != 0) return true;
            if (separator == 0) break;
            separator = name.rfind("::", separator - 1);
        }
        return false;
    };

    // A symbol may be reported by several binaries; count it once. Type
    // evidence collapses by name (vtable / typeinfo / typeinfo name).
    std::unordered_set<std::string> seen;
    std::unordered_set<std::string> matched_functions;
    for (const SurfaceItem &item : binary) {
        const std::string key = item.kind == SurfaceKind::TYPE
                                  ? std::string("type\0") + item.name
                                  : std::string("function\0") + (item.symbol.empty() ? item.name : item.symbol);
        if (!seen.insert(key).second) continue;

        if (item.kind == SurfaceKind::FUNCTION) {
            ++report.binary_functions;
            const bool known = declared_functions.count(item.symbol) != 0
                            || declared_functions.count(item.name) != 0
                            || covered_by_declared_type(item.name);
            if (known) {
                ++report.covered_functions;
                matched_functions.insert(item.symbol);
                matched_functions.insert(item.name);
            } else {
                report.undeclared_functions.push_back(item);
            }
        } else {
            ++report.binary_types;
            if (declared_types.count(item.name) != 0) {
                ++report.covered_types;
            } else {
                report.undeclared_types.push_back(item);
            }
        }
    }

    std::set<std::string> missing;
    for (const Function &function : module.functions) {
        if (!function.symbol.empty() && matched_functions.count(function.symbol) != 0) continue;
        if (matched_functions.count(function.name) != 0) continue;
        if (!missing.insert(function.name).second) continue;
        report.missing_functions.push_back({SurfaceKind::FUNCTION, {}, function.name, report.artifact_path});
    }

    const auto by_name = [](const SurfaceItem &a, const SurfaceItem &b) {
        return a.name == b.name ? a.symbol < b.symbol : a.name < b.name;
    };
    std::sort(report.undeclared_functions.begin(), report.undeclared_functions.end(), by_name);
    std::sort(report.undeclared_types.begin(), report.undeclared_types.end(), by_name);
    std::sort(report.missing_functions.begin(), report.missing_functions.end(), by_name);

    // Collapse ABI aliases with the same readable name (D0/D1/D2 destructors,
    // thunks, vtable/typeinfo triplets) into one reported entry.
    const auto collapse = [](std::vector<SurfaceItem> &items) {
        std::vector<SurfaceItem> unique;
        std::unordered_set<std::string> names;
        for (SurfaceItem &item : items)
            if (names.insert(item.name).second) unique.push_back(std::move(item));
        items = std::move(unique);
    };
    collapse(report.undeclared_functions);
    collapse(report.undeclared_types);

    // A member of a type that is already reported as undeclared is a
    // consequence of the type gap, not a second finding.
    if (!report.undeclared_types.empty()) {
        std::unordered_set<std::string> type_names;
        type_names.reserve(report.undeclared_types.size());
        for (const SurfaceItem &item : report.undeclared_types)
            type_names.insert(item.name);
        const auto belongs_to_undeclared_type = [&type_names](const std::string &name) {
            std::size_t separator = name.rfind("::");
            while (separator != std::string::npos) {
                if (type_names.count(name.substr(0, separator)) != 0) return true;
                if (separator == 0) break;
                separator = name.rfind("::", separator - 1);
            }
            return false;
        };
        report.undeclared_functions.erase(
            std::remove_if(report.undeclared_functions.begin(), report.undeclared_functions.end(),
                [&](const SurfaceItem &item) { return belongs_to_undeclared_type(item.name); }),
            report.undeclared_functions.end());
    }
    return true;
}

void surface_coverage_to_text(const SurfaceCoverage &report, std::string &output) {
    output += "surface coverage: ";
    output += report.artifact_path;
    output += "\n";
    for (const std::string &binary : report.binaries) {
        output += "  binary: ";
        output += binary;
        output += "\n";
    }
    output += "  functions: declared="
            + std::to_string(report.declared_functions)
            + " binary="
            + std::to_string(report.binary_functions)
            + " covered="
            + std::to_string(report.covered_functions)
            + "\n";
    if (!report.undeclared_functions.empty()) {
        output += "  undeclared functions (in binary, not in artifact):\n";
        for (const SurfaceItem &item : report.undeclared_functions) {
            output += "    ";
            output += item.name;
            if (!item.symbol.empty() && item.symbol != item.name) {
                output += "  [";
                output += item.symbol;
                output += "]";
            }
            output += "\n";
        }
    }
    if (!report.missing_functions.empty()) {
        output += "  declared but not observed in the binary:\n";
        for (const SurfaceItem &item : report.missing_functions) {
            output += "    ";
            output += item.name;
            output += "\n";
        }
    }
    output += "  types: declared="
            + std::to_string(report.declared_types)
            + " binary-evidence="
            + std::to_string(report.binary_types)
            + " covered="
            + std::to_string(report.covered_types)
            + "\n";
    if (!report.undeclared_types.empty()) {
        output += "  undeclared types (vtable/typeinfo in binary, not in artifact):\n";
        for (const SurfaceItem &item : report.undeclared_types) {
            output += "    ";
            output += item.name;
            output += "\n";
        }
    }
    if (report.consistent()) {
        output += "  result: covered\n";
        return;
    }
    output += "  result: drift\n";
    output += "  "
            + std::to_string(report.undeclared_functions.size())
            + " undeclared function(s), "
            + std::to_string(report.undeclared_types.size())
            + " undeclared type(s)\n";
}

void surface_coverage_to_json(const SurfaceCoverage &report, std::string &output) {
    output += "{\n";
    indent(output, 1);
    output += "\"schema\": \"abix.surface/1\",\n";
    indent(output, 1);
    output += "\"artifact\": ";
    json_string(output, report.artifact_path);
    output += ",\n";
    indent(output, 1);
    output += "\"binaries\": [";
    for (std::size_t i = 0; i < report.binaries.size(); ++i) {
        if (i != 0) output += ", ";
        json_string(output, report.binaries[i]);
    }
    output += "],\n";
    indent(output, 1);
    output += "\"dwarf\": ";
    output += report.dwarf_used ? "true" : "false";
    output += ",\n";

    indent(output, 1);
    output += "\"functions\": {\n";
    write_count(output, "declared", report.declared_functions, false);
    write_count(output, "binary", report.binary_functions, false);
    write_count(output, "covered", report.covered_functions, false);
    indent(output, 2);
    output += "\"undeclared\": ";
    write_items(output, report.undeclared_functions, 2);
    output += ",\n";
    indent(output, 2);
    output += "\"missing\": ";
    write_items(output, report.missing_functions, 2);
    output += "\n";
    indent(output, 1);
    output += "},\n";

    indent(output, 1);
    output += "\"types\": {\n";
    write_count(output, "declared", report.declared_types, false);
    write_count(output, "binary", report.binary_types, false);
    write_count(output, "covered", report.covered_types, false);
    indent(output, 2);
    output += "\"undeclared\": ";
    write_items(output, report.undeclared_types, 2);
    output += "\n";
    indent(output, 1);
    output += "},\n";

    indent(output, 1);
    output += "\"consistent\": ";
    output += report.consistent() ? "true" : "false";
    output += "\n}\n";
}

}   // namespace skl::amc::query

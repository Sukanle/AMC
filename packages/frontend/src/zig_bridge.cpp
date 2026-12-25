// Z4: generated consumer/producer bridge for source-marked Zig modules.
//
// Zig has no attribute syntax, so `// @amc(expose)` / `// @abix(expose, ...)`
// markers select declarations. Plain `pub fn` declarations are Zig-internal
// and cannot be exported with a stable C ABI entry name; this bridge contains
// the generated `export fn` forwarding wrappers. It also emits a comptime
// `@typeInfo` table and assertions that compare Zig's reflected layout and
// signatures with the facts recorded in the `.abix` artifact. A mismatch is a
// Zig compile error, never a silently accepted drift.
module;

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module skl.amc.frontend;
import skl.amc.lang;
import skl.amc.core;

namespace skl::amc::lang::zig {
namespace {

std::string trim_copy(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

bool starts_with(const std::string &text, const char *prefix) { return text.rfind(prefix, 0) == 0; }

bool is_identifier_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }

bool is_identifier_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

bool is_zig_keyword(const std::string &s) {
    static const char * const keywords[] = {"addrspace", "align", "allowzero", "and", "anyframe", "anytype", "asm",
        "async", "await", "break", "callconv", "catch", "comptime", "const", "continue", "defer", "else", "enum",
        "errdefer", "error", "export", "extern", "fn", "for", "if", "inline", "linksection", "noalias", "noinline",
        "nosuspend", "opaque", "or", "orelse", "packed", "pub", "resume", "return", "struct", "suspend", "switch",
        "test", "threadlocal", "try", "union", "unreachable", "usingnamespace", "var", "volatile", "while"};
    for (const char *k : keywords)
        if (s == k) return true;
    return false;
}

std::string zig_ident(const std::string &name) {
    if (!name.empty() && is_identifier_start(name.front()) && !is_zig_keyword(name) && [&]() {
            for (const char c : name)
                if (!is_identifier_char(c)) return false;
            return true;
        }())
        return name;
    std::string out = "@\"";
    for (const char c : name) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    out += '"';
    return out;
}

std::string zig_string(const std::string &value) {
    std::string out = "\"";
    for (const char raw : value) {
        const auto c = static_cast<unsigned char>(raw);
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0X20)
                    out += std::format("\\x{:02x}", c);
                else
                    out.push_back(static_cast<char>(c));
                break;
        }
    }
    out += '"';
    return out;
}

// Replace source type names with `<module alias>.<type>` in a type spelling so
// the bridge can reference types declared in imported Zig files.
std::string render_type(const std::string &spelling, const std::map<std::string, std::string> &type_aliases) {
    const std::string text = trim_copy(spelling);
    std::string out;
    size_t i = 0;
    while (i < text.size()) {
        if (is_identifier_start(text[i])) {
            size_t j = i + 1;
            while (j < text.size() && is_identifier_char(text[j]))
                ++j;
            const std::string word = text.substr(i, j - i);
            if (const auto found = type_aliases.find(word); found != type_aliases.end())
                out += found->second + "." + zig_ident(word);
            else
                out += word;
            i = j;
            continue;
        }
        out.push_back(text[i++]);
    }
    return out;
}

// Express `target` (a generated bridge path) relative to the source base so
// the generated build helper can use `b.path(...)` from a project-root build.zig.
std::string relative_to_base(const std::string &base_dir, const std::string &target) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path base = base_dir.empty() ? fs::current_path(ec) : fs::path(base_dir);
    fs::path path = fs::path(target);
    if (path.is_relative()) path = base / path;
    base = base.lexically_normal();
    path = path.lexically_normal();
    fs::path abs_base = fs::absolute(base, ec);
    if (ec) abs_base = base;
    fs::path abs_path = fs::absolute(path, ec);
    if (ec) abs_path = path;
    fs::path relative = abs_path.lexically_relative(abs_base);
    if (relative.empty()) relative = path;
    return relative.generic_string();
}

bool is_void_spelling(const std::string &spelling) {
    const std::string text = trim_copy(spelling);
    return text.empty() || text == "void";
}

}   // namespace

ZigBridgeResult build_bridge_source(const SourceModule &source, const amc::ABIModule &module,
    const ZigTargetFacts &target, const std::string &bridge_path, const std::string &base_dir) {
    (void)target;
    ZigBridgeResult result;
    std::map<std::string, const Declaration *> declarations;
    for (const auto &declaration : source.declarations)
        declarations.emplace(declaration.name, &declaration);

    std::map<std::string, const Declaration *> plain_wrappers;
    for (const auto &declaration : source.declarations) {
        if (declaration.kind != DeclarationKind::PLAIN_FN || !declaration.source_exposed) continue;
        const std::string wrapper = declaration.has_expose_name ? declaration.expose_name : "abix_" + declaration.name;
        plain_wrappers.emplace(wrapper, &declaration);
    }

    const auto is_type_kind = [](DeclarationKind kind) {
        return kind == DeclarationKind::EXTERN_STRUCT
            || kind == DeclarationKind::PACKED_STRUCT
            || kind == DeclarationKind::UNION
            || kind == DeclarationKind::OPAQUE
            || kind == DeclarationKind::ENUM
            || kind == DeclarationKind::ALIAS;
    };

    // Imports: one alias per source file that declares an ABI-relevant entity.
    std::map<std::string, std::string> file_aliases;
    std::vector<std::pair<std::string, std::string>> file_order;   // alias, file
    const auto ensure_file = [&](const std::string &file) -> const std::string & {
        const auto found = file_aliases.find(file);
        if (found != file_aliases.end()) return found->second;
        const std::string alias = "amc_src_" + std::to_string(file_aliases.size());
        file_aliases.emplace(file, alias);
        file_order.emplace_back(alias, file);
        return file_aliases.at(file);
    };

    std::map<std::string, std::string> type_aliases;
    for (const auto &declaration : source.declarations) {
        if (!is_type_kind(declaration.kind) || declaration.location.file.empty()) continue;
        if (!declaration.source_exposed) {
            // Unselected declarations can still be dependencies of exported
            // functions; import their file if the type appears in the module.
            bool in_module = false;
            for (const auto &type : module.types)
                if (type.name == declaration.name) {
                    in_module = true;
                    break;
                }
            if (!in_module) continue;
        }
        const std::string &alias = ensure_file(std::string(declaration.location.file));
        type_aliases.emplace(declaration.name, alias);
    }
    // Any marked plain function needs its source file imported even if it only
    // uses primitive types.
    for (const auto &[wrapper, declaration] : plain_wrappers) {
        (void)wrapper;
        if (declaration->source_exposed) ensure_file(std::string(declaration->location.file));
    }
    // Marked existing functions and types also need imports for provenance and
    // reflection checks.
    for (const auto &declaration : source.declarations) {
        if (!declaration.source_exposed) continue;
        if (declaration.location.file.empty()) continue;
        ensure_file(std::string(declaration.location.file));
    }

    // Plan wrapper functions and reflection entries.
    struct FunctionEntry {
        const amc::Function *function = nullptr;
        const Declaration *declaration = nullptr;
        bool wrapper = false;
        std::string source_expr;
        std::string wrapper_name;
    };
    std::vector<FunctionEntry> functions;
    for (const auto &function : module.functions) {
        const Declaration *declaration = nullptr;
        bool wrapper = false;
        if (const auto found = plain_wrappers.find(function.name); found != plain_wrappers.end()) {
            declaration = found->second;
            wrapper = true;
        } else if (const auto found = declarations.find(function.name); found != declarations.end()) {
            if (found->second->kind == DeclarationKind::EXTERN_FN
                || found->second->kind == DeclarationKind::EXPORT_FN
                || found->second->kind == DeclarationKind::PLAIN_FN)
                declaration = found->second;
        }
        if (declaration == nullptr || declaration->location.file.empty()) continue;
        const std::string &alias = ensure_file(std::string(declaration->location.file));
        FunctionEntry entry;
        entry.function = &function;
        entry.declaration = declaration;
        entry.wrapper = wrapper;
        entry.source_expr = alias + "." + zig_ident(declaration->name);
        entry.wrapper_name = function.name;
        functions.push_back(std::move(entry));
    }

    // Types reflected from the `.abix` module and compared with Zig @typeInfo.
    struct TypeEntry {
        std::string name;
        std::string expr;
        bool as_struct = false;
        bool check_fields = false;
        uint32_t size = 0;
        uint32_t align = 1;
        uint32_t field_count = 0;
        const Declaration *declaration = nullptr;
        const amc::Type *type = nullptr;
    };
    std::vector<TypeEntry> types;
    for (const auto &type : module.types) {
        if (type.name.empty()) continue;
        const auto found = declarations.find(type.name);
        if (found == declarations.end() || !is_type_kind(found->second->kind)) continue;
        const Declaration &declaration = *found->second;
        if (declaration.kind == DeclarationKind::OPAQUE) continue;
        if (type.name.empty() || (type.flags & amc::type_opaque) != 0) continue;
        TypeEntry entry;
        entry.name = type.name;
        entry.type = &type;
        entry.declaration = &declaration;
        const std::string &alias = ensure_file(std::string(declaration.location.file));
        entry.expr = alias + "." + zig_ident(type.name);
        entry.as_struct =
            declaration.kind == DeclarationKind::EXTERN_STRUCT || declaration.kind == DeclarationKind::PACKED_STRUCT;
        entry.check_fields = declaration.kind == DeclarationKind::EXTERN_STRUCT
                          && !declaration.record.packed
                          && !declaration.record.is_union;
        entry.size = type.size;
        entry.align = type.align == 0 ? 1 : type.align;
        entry.field_count = entry.as_struct ? type.field_count : 0;
        types.push_back(std::move(entry));
    }

    std::string source_text;
    source_text += "// Generated by `amc` - Zig source-marker bridge.\n";
    source_text += "// Compile this file together with the listed Zig source files. It exports\n";
    source_text += "// the generated C ABI wrappers and verifies the `.abix` layout/signatures\n";
    source_text += "// against Zig's comptime `@typeInfo` facts.\n";
    source_text += "const std = @import(\"std\");\n\n";
    for (const auto &[alias, file] : file_order) {
        source_text += std::format("// source module {} = {}\n", alias, file);
        source_text += std::format("const {} = @import({});\n", alias, zig_string(alias));
    }
    if (!file_order.empty()) source_text += "\n";
    source_text +=
        "pub const AmcExpectedType = struct {\n"
        "    name: []const u8,\n"
        "    size: usize,\n"
        "    alignment: usize,\n"
        "    field_count: usize,\n"
        "};\n"
        "pub const AmcTypeInfo = struct {\n"
        "    name: []const u8,\n"
        "    size: usize,\n"
        "    alignment: usize,\n"
        "    field_count: usize,\n"
        "};\n"
        "pub const AmcExpectedFunction = struct {\n"
        "    name: []const u8,\n"
        "    param_count: usize,\n"
        "};\n"
        "pub const AmcFunctionInfo = struct {\n"
        "    name: []const u8,\n"
        "    param_count: usize,\n"
        "};\n\n"
        "fn amcReflectType(comptime T: type, comptime name: []const u8, comptime as_struct: bool) "
        "AmcTypeInfo {\n"
        "    const count: usize = if (!as_struct) 0 else switch (@typeInfo(T)) {\n"
        "        .@\"struct\" => |s| s.field_names.len,\n"
        "        else => 0,\n"
        "    };\n"
        "    return .{ .name = name, .size = @sizeOf(T), .alignment = @alignOf(T), "
        ".field_count = count };\n"
        "}\n\n"
        "fn amcReflectFunction(comptime F: type, comptime name: []const u8) AmcFunctionInfo {\n"
        "    const info = @typeInfo(F).@\"fn\";\n"
        "    return .{ .name = name, .param_count = info.param_types.len };\n"
        "}\n\n"
        "fn amcCheckFields(comptime T: type, comptime names: []const []const u8, comptime offsets: "
        "[]const usize, comptime types: []const type) void {\n"
        "    const info = @typeInfo(T);\n"
        "    switch (info) {\n"
        "        .@\"struct\" => |s| {\n"
        "            if (s.field_names.len != names.len) @compileError(\"AMC field count mismatch\");\n"
        "            if (s.field_types.len != names.len) @compileError(\"AMC field type count mismatch\");\n"
        "            inline for (s.field_names, 0..) |field_name, i| {\n"
        "                if (!std.mem.eql(u8, field_name, names[i])) @compileError(\"AMC field name "
        "mismatch\");\n"
        "                if (@offsetOf(T, field_name) != offsets[i]) @compileError(\"AMC field offset "
        "mismatch\");\n"
        "                if (s.field_types[i] != types[i]) @compileError(\"AMC field type mismatch\");\n"
        "            }\n"
        "        },\n"
        "        else => @compileError(\"AMC expected a struct type\"),\n"
        "    }\n"
        "}\n\n"
        "fn amcCheckFunction(comptime F: type, comptime params: []const type, comptime Ret: type) void {\n"
        "    const info = @typeInfo(F).@\"fn\";\n"
        "    if (info.param_types.len != params.len) @compileError(\"AMC function parameter count "
        "mismatch\");\n"
        "    inline for (params, 0..) |expected, i| {\n"
        "        if (info.param_types[i].? != expected) @compileError(\"AMC function parameter type "
        "mismatch\");\n"
        "    }\n"
        "    if (info.return_type.? != Ret) @compileError(\"AMC function return type mismatch\");\n"
        "}\n\n";
    for (const auto &entry : functions) {
        if (!entry.wrapper) continue;
        const Declaration &declaration = *entry.declaration;
        const FunctionDecl &raw = declaration.function;
        std::string params;
        std::string args;
        for (size_t i = 0; i < raw.parameters.size(); ++i) {
            if (i != 0) {
                params += ", ";
                args += ", ";
            }
            params += std::format("p{}: {}", i, render_type(raw.parameters[i].type.text, type_aliases));
            args += std::format("p{}", i);
        }
        const bool returns_void = is_void_spelling(raw.return_type.text);
        const std::string return_type = returns_void ? "void" : render_type(raw.return_type.text, type_aliases);
        source_text +=
            std::format("export fn {}({}) callconv(.c) {} {{\n", zig_ident(entry.wrapper_name), params, return_type);
        if (returns_void)
            source_text += std::format("    {};", entry.source_expr + "(" + args + ")");
        else
            source_text += std::format("    return {}({});", entry.source_expr, args);
        source_text += "\n}\n\n";
    }

    source_text += "pub const amc_expected_types = [_]AmcExpectedType{\n";
    for (const auto &entry : types)
        source_text += std::format("    .{{ .name = {}, .size = {}, .alignment = {}, .field_count = {} }},\n",
            zig_string(entry.name), entry.size, entry.align, entry.field_count);
    source_text += "};\n";
    source_text += "pub const amc_reflected_types = [_]AmcTypeInfo{\n";
    for (const auto &entry : types)
        source_text += std::format("    amcReflectType({}, {}, {}),\n", entry.expr, zig_string(entry.name),
            entry.as_struct ? "true" : "false");
    source_text += "};\n\n";

    source_text += "pub const amc_expected_functions = [_]AmcExpectedFunction{\n";
    for (const auto &entry : functions)
        source_text += std::format("    .{{ .name = {}, .param_count = {} }},\n", zig_string(entry.function->name),
            entry.function->params.size());
    source_text += "};\n";
    source_text += "pub const amc_reflected_functions = [_]AmcFunctionInfo{\n";
    for (const auto &entry : functions)
        source_text += std::format(
            "    amcReflectFunction(@TypeOf({}), {}),\n", entry.source_expr, zig_string(entry.function->name));
    source_text += "};\n\n";

    source_text += "comptime {\n";
    source_text +=
        "    if (amc_reflected_types.len != amc_expected_types.len) @compileError(\"AMC type table count "
        "mismatch\");\n";
    source_text += "    for (amc_expected_types, 0..) |expected, i| {\n";
    source_text += "        const actual = amc_reflected_types[i];\n";
    source_text +=
        "        if (!std.mem.eql(u8, actual.name, expected.name)) @compileError(\"AMC type name "
        "mismatch\");\n";
    source_text += "        if (actual.size != expected.size) @compileError(\"AMC type size mismatch\");\n";
    source_text +=
        "        if (actual.alignment != expected.alignment) @compileError(\"AMC type alignment "
        "mismatch\");\n";
    source_text +=
        "        if (actual.field_count != expected.field_count) @compileError(\"AMC type field count "
        "mismatch\");\n";
    source_text += "    }\n";
    source_text +=
        "    if (amc_reflected_functions.len != amc_expected_functions.len) @compileError(\"AMC function "
        "table count mismatch\");\n";
    source_text += "    for (amc_expected_functions, 0..) |expected, i| {\n";
    source_text += "        const actual = amc_reflected_functions[i];\n";
    source_text +=
        "        if (!std.mem.eql(u8, actual.name, expected.name)) @compileError(\"AMC function name "
        "mismatch\");\n";
    source_text +=
        "        if (actual.param_count != expected.param_count) @compileError(\"AMC function parameter "
        "count mismatch\");\n";
    source_text += "    }\n";
    for (const auto &entry : types) {
        source_text +=
            std::format("    if (@sizeOf({}) != {}) @compileError(\"AMC Zig boundary: type '{}' size mismatch\");\n",
                entry.expr, entry.size, entry.name);
        source_text += std::format(
            "    if (@alignOf({}) != {}) @compileError(\"AMC Zig boundary: type '{}' alignment mismatch\");\n",
            entry.expr, entry.align, entry.name);
        if (!entry.check_fields) continue;
        const amc::Type &type = *entry.type;
        const Declaration &declaration = *entry.declaration;
        if (type.field_count != declaration.record.fields.size()
            || type.field_begin > module.fields.size()
            || type.field_count > module.fields.size() - type.field_begin)
            continue;
        std::string names;
        std::string offsets;
        std::string field_types;
        for (uint32_t i = 0; i < type.field_count; ++i) {
            if (i != 0) {
                names += ", ";
                offsets += ", ";
                field_types += ", ";
            }
            const auto &field = module.fields[type.field_begin + i];
            names += zig_string(field.name);
            offsets += std::to_string(field.offset);
            field_types += render_type(declaration.record.fields[i].type.text, type_aliases);
            source_text += std::format(
                "    if (@offsetOf({}, {}) != {}) @compileError(\"AMC Zig boundary: field '{}.{}' offset "
                "mismatch\");\n",
                entry.expr, zig_string(field.name), field.offset, entry.name, field.name);
            source_text += std::format(
                "    if (@FieldType({}, {}) != {}) @compileError(\"AMC Zig boundary: field '{}.{}' type "
                "mismatch\");\n",
                entry.expr, zig_string(field.name), render_type(declaration.record.fields[i].type.text, type_aliases),
                entry.name, field.name);
        }
        source_text += std::format(
            "    amcCheckFields({}, &.{{ {} }}, &.{{ {} }}, &.{{ {} }});\n", entry.expr, names, offsets, field_types);
    }
    for (const auto &entry : functions) {
        const Declaration &declaration = *entry.declaration;
        const FunctionDecl &raw = declaration.function;
        std::string param_types;
        for (size_t i = 0; i < raw.parameters.size(); ++i) {
            if (i != 0) param_types += ", ";
            param_types += render_type(raw.parameters[i].type.text, type_aliases);
        }
        const std::string return_type =
            is_void_spelling(raw.return_type.text) ? "void" : render_type(raw.return_type.text, type_aliases);
        source_text += std::format(
            "    amcCheckFunction(@TypeOf({}), &.{{ {} }}, {});\n", entry.source_expr, param_types, return_type);
        if (entry.wrapper) {
            source_text += std::format(
                "    if (!std.meta.eql(@typeInfo(@TypeOf({})).@\"fn\".attrs.@\"callconv\", "
                "std.builtin.CallingConvention.c)) @compileError(\"AMC wrapper calling convention mismatch\");\n",
                zig_ident(entry.wrapper_name));
        }
    }
    source_text += "}\n";

    result.source = std::move(source_text);

    // Build helper: imported from the project's root build.zig so source files
    // are wired as `amc_src_N` modules automatically instead of by hand.
    const std::string bridge_rel = relative_to_base(base_dir, bridge_path);
    std::string build;
    build += "// Generated by `amc` - Zig producer build helper.\n";
    build += "// Import this from the project root build.zig:\n";
    build += "//   const amc_bridge = @import(\"generated/abix/build.zig\");\n";
    build += "//   const lib = amc_bridge.addLibrary(b, \"<name>\", target, optimize);\n";
    build += "const std = @import(\"std\");\n\n";
    build +=
        "pub fn addModule(b: *std.Build, target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode) "
        "*std.Build.Module {\n";
    build += "    const bridge = b.createModule(.{\n";
    build += std::format("        .root_source_file = b.path({}),\n", zig_string(bridge_rel));
    build += "        .target = target,\n";
    build += "        .optimize = optimize,\n";
    build += "        .link_libc = true,\n";
    build += "    });\n";
    for (const auto &[alias, file] : file_order) {
        build += std::format("    const {} = b.createModule(.{{\n", alias);
        build += std::format("        .root_source_file = b.path({}),\n", zig_string(file));
        build += "        .target = target,\n";
        build += "        .optimize = optimize,\n";
        build += "        .link_libc = true,\n";
        build += "    });\n";
        build += std::format("    bridge.addImport({}, {});\n", zig_string(alias), alias);
    }
    build += "    return bridge;\n}\n\n";
    build +=
        "pub fn addLibrary(b: *std.Build, name: []const u8, target: std.Build.ResolvedTarget, optimize: "
        "std.builtin.OptimizeMode) *std.Build.Step.Compile {\n";
    build += "    const module = addModule(b, target, optimize);\n";
    build += "    return b.addLibrary(.{ .name = name, .root_module = module, .linkage = .dynamic });\n";
    build += "}\n";
    result.build_source = std::move(build);
    return result;
}

}   // namespace skl::amc::lang::zig

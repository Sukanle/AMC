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
import skl.amc.frontend;

import skl.amc.lang;
import skl.amc.core;
import mcpplibs.mtest;

using mcpplibs::mtest::fail;

#include <cstdint>
#include <string_view>
#include <utility>

#include <format>
#include <print>

#include <cstdio>
#include <string>
#include <vector>

namespace amc = skl::amc;

namespace {


void check(bool condition, const char *message) {
    if (!condition) fail(message);
}

using skl::amc::lang::zig::LexResult;
using skl::amc::lang::zig::TokenKind;

LexResult lex(const char *source) {
    return skl::amc::lang::zig::lex_source(std::string_view(source), std::string_view("test.zig"));
}

void expect_tokens(
    const char *source, const std::vector<std::pair<TokenKind, std::string>> &expected, const char *message) {
    const LexResult result = lex(source);
    bool ok = result.ok() && result.tokens.size() == expected.size() + 1;
    if (ok) {
        for (size_t i = 0; i < expected.size(); ++i) {
            if (result.tokens[i].kind != expected[i].first
                || std::string(result.tokens[i].text) != expected[i].second) {
                std::print(stderr, "  token {}: got {} `{}`, expected {} `{}`\n", i,
                    skl::amc::lang::zig::token_kind_name(result.tokens[i].kind), std::string(result.tokens[i].text),
                    skl::amc::lang::zig::token_kind_name(expected[i].first), expected[i].second);
                ok = false;
                break;
            }
        }
    }
    if (ok && result.tokens.back().kind != TokenKind::END) ok = false;
    check(ok, message);
}

}   // namespace

mcpplibs::mtest::UTest zig_frontend_test{
    "zig_frontend_test", [] {
        expect_tokens("pub fn add(a: i32, b: i32) i32 { return a + b; }",
            {
                {   TokenKind::KEYWORD,    "pub"},
                {   TokenKind::KEYWORD,     "fn"},
                {TokenKind::IDENTIFIER,    "add"},
                {     TokenKind::PUNCT,      "("},
                {TokenKind::IDENTIFIER,      "a"},
                {     TokenKind::PUNCT,      ":"},
                {TokenKind::IDENTIFIER,    "i32"},
                {     TokenKind::PUNCT,      ","},
                {TokenKind::IDENTIFIER,      "b"},
                {     TokenKind::PUNCT,      ":"},
                {TokenKind::IDENTIFIER,    "i32"},
                {     TokenKind::PUNCT,      ")"},
                {TokenKind::IDENTIFIER,    "i32"},
                {     TokenKind::PUNCT,      "{"},
                {   TokenKind::KEYWORD, "return"},
                {TokenKind::IDENTIFIER,      "a"},
                {     TokenKind::PUNCT,      "+"},
                {TokenKind::IDENTIFIER,      "b"},
                {     TokenKind::PUNCT,      ";"},
                {     TokenKind::PUNCT,      "}"},
        },
            "declaration tokens");

        {
            const LexResult result = lex("const x = 1;\nconst y = 2;\n");
            bool ok = result.ok() && result.tokens.size() == 11;
            if (ok) {
                const auto &second_const = result.tokens[5];
                ok = second_const.text == "const"
                  && second_const.location.line == 2
                  && second_const.location.column == 1
                  && second_const.location.file == "test.zig";
                const auto &equals = result.tokens[7];
                ok = ok && equals.text == "=" && equals.location.line == 2 && equals.location.column == 9;
            }
            check(ok, "source locations track lines and columns");
        }

        expect_tokens("error errors @sizeOf @\"foo bar\"",
            {
                {   TokenKind::KEYWORD,        "error"},
                {TokenKind::IDENTIFIER,       "errors"},
                {   TokenKind::BUILTIN,      "@sizeOf"},
                {TokenKind::IDENTIFIER, "@\"foo bar\""},
        },
            "keywords, identifiers and builtins");

        expect_tokens("0x1F 0b1010 0o77 1_000 3.5 1e-9 0x1.8p3",
            {
                {TokenKind::INTEGER,    "0x1F"},
                {TokenKind::INTEGER,  "0b1010"},
                {TokenKind::INTEGER,    "0o77"},
                {TokenKind::INTEGER,   "1_000"},
                {  TokenKind::FLOAT,     "3.5"},
                {  TokenKind::FLOAT,    "1e-9"},
                {  TokenKind::FLOAT, "0x1.8p3"},
        },
            "numeric literals");

        expect_tokens("\"line\\n\" 'a' '\\n' '\\x41'",
            {
                {TokenKind::STRING, "\"line\\n\""},
                {  TokenKind::CHAR,         "'a'"},
                {  TokenKind::CHAR,       "'\\n'"},
                {  TokenKind::CHAR,     "'\\x41'"},
        },
            "string and character literals");

        {
            const LexResult result = lex("const s =\n    \\\\line one\n    \\\\line two\n;\n");
            bool ok = result.ok() && result.tokens.size() == 6;
            if (ok) {
                const auto &text = result.tokens[3];
                ok = text.kind == TokenKind::MULTILINE_STRING
                  && text.text.contains("line one")
                  && text.text.contains("line two")
                  && text.location.line == 2;
            }
            check(ok, "multiline string tokens span continuation lines");
        }

        expect_tokens("// comment\n/* block */ x",
            {
                {TokenKind::IDENTIFIER, "x"}
        },
            "comments are skipped");

        expect_tokens("a <<= b; c ... d; e ** f; g.?; h..i",
            {
                {TokenKind::IDENTIFIER,   "a"},
                {     TokenKind::PUNCT, "<<="},
                {TokenKind::IDENTIFIER,   "b"},
                {     TokenKind::PUNCT,   ";"},
                {TokenKind::IDENTIFIER,   "c"},
                {     TokenKind::PUNCT, "..."},
                {TokenKind::IDENTIFIER,   "d"},
                {     TokenKind::PUNCT,   ";"},
                {TokenKind::IDENTIFIER,   "e"},
                {     TokenKind::PUNCT,  "**"},
                {TokenKind::IDENTIFIER,   "f"},
                {     TokenKind::PUNCT,   ";"},
                {TokenKind::IDENTIFIER,   "g"},
                {     TokenKind::PUNCT,  ".?"},
                {     TokenKind::PUNCT,   ";"},
                {TokenKind::IDENTIFIER,   "h"},
                {     TokenKind::PUNCT,  ".."},
                {TokenKind::IDENTIFIER,   "i"},
        },
            "punctuation uses longest match");

        {
            const LexResult unterminated_string = lex("const s = \"oops\n");
            check(unterminated_string.errors.size() == 1
                      && unterminated_string.errors[0].location.line == 1
                      && unterminated_string.errors[0].message == "unterminated string literal",
                "unterminated string is reported");

            const LexResult unterminated_char = lex("const c = 'oops\n");
            check(unterminated_char.errors.size() == 1
                      && unterminated_char.errors[0].message == "unterminated character literal",
                "unterminated character literal is reported");

            const LexResult unterminated_comment = lex("/* never closed");
            check(unterminated_comment.errors.size() == 1
                      && unterminated_comment.errors[0].message == "unterminated block comment",
                "unterminated block comment is reported");
        }

        {
            const skl::amc::lang::zig::SourceModule module = skl::amc::lang::zig::parse_source(
                std::string_view("pub const Point = extern struct { x: i32, y: f64 };\n"
                                 "pub const Handle = opaque {};\n"
                                 "pub const Color = enum(u8) { red, green = 2, blue, };\n"
                                 "pub const PointPtr = *const Point;\n"
                                 "pub extern fn add(a: i32, b: i32) callconv(.c) i32;\n"
                                 "pub export fn scale(value: f64) f64 { return value * 2.0; }\n"),
                std::string_view("api.zig"));
            using skl::amc::lang::zig::DeclarationKind;
            bool ok = module.ok() && module.declarations.size() == 6;
            if (ok) {
                const auto &point = module.declarations[0];
                ok = point.kind == DeclarationKind::EXTERN_STRUCT
                  && point.name == "Point"
                  && point.record.fields.size() == 2
                  && point.record.fields[0].name == "x"
                  && point.record.fields[0].type.text == "i32"
                  && point.record.fields[1].type.text == "f64"
                  && point.location.file == "api.zig"
                  && point.location.line == 1;
            }
            if (ok) {
                const auto &handle = module.declarations[1];
                ok = handle.kind == DeclarationKind::OPAQUE && handle.name == "Handle";
            }
            if (ok) {
                const auto &color = module.declarations[2];
                ok = color.kind == DeclarationKind::ENUM
                  && color.enumeration.underlying == "u8"
                  && color.enumeration.enumerators.size() == 3
                  && color.enumeration.enumerators[0] == "red"
                  && color.enumeration.enumerators[1] == "green"
                  && color.enumeration.enumerators[2] == "blue";
            }
            if (ok) {
                const auto &alias = module.declarations[3];
                ok = alias.kind == DeclarationKind::ALIAS
                  && alias.name == "PointPtr"
                  && alias.alias.target.text == "*const Point";
            }
            if (ok) {
                const auto &function = module.declarations[4];
                ok = function.kind == DeclarationKind::EXTERN_FN
                  && function.name == "add"
                  && function.function.parameters.size() == 2
                  && function.function.parameters[0].name == "a"
                  && function.function.parameters[0].type.text == "i32"
                  && function.function.return_type.text == "i32"
                  && function.function.callconv == "c";
            }
            if (ok) {
                const auto &function = module.declarations[5];
                ok = function.kind == DeclarationKind::EXPORT_FN
                  && function.name == "scale"
                  && function.function.parameters.size() == 1
                  && function.function.parameters[0].type.text == "f64"
                  && function.function.return_type.text == "f64";
            }
            check(ok, "parser discovers extern struct/opaque/enum/alias/extern fn/export fn");
        }

        {
            const skl::amc::lang::zig::SourceModule module =
                skl::amc::lang::zig::parse_source(std::string_view("const Plain = struct { x: i32 };\n"
                                                                   "fn hidden() void {}\n"
                                                                   "comptime { const x = 1; }\n"
                                                                   "test \"hidden\" {}\n"
                                                                   "var global: i32 = 0;\n"));
            check(module.ok() && module.declarations.empty() && module.non_abi_types.count("Plain") == 1,
                "non-ABI top-level declarations are skipped without entering the surface");
        }

        {
            const skl::amc::lang::zig::SourceModule module =
                skl::amc::lang::zig::parse_source(std::string_view("const Plain = struct { x: i32 };\n"
                                                                   "const Use = extern struct { p: Plain };\n"));
            const auto layout = skl::amc::lang::zig::compute_layout(module, skl::amc::lang::zig::ZigTargetFacts{});
            const bool diagnosed = module.ok()
                                && !layout.ok()
                                && layout.errors.size() == 1
                                && layout.errors[0].message.contains("Zig-defined layout");
            check(diagnosed, "referencing a plain struct fails with the non-ABI reason");
        }

        {
            const skl::amc::lang::zig::SourceModule module = skl::amc::lang::zig::parse_source(
                std::string_view("pub const Packed = packed struct { a: u3, b: u5 };\n"
                                 "pub const U = extern union { i: i32, f: f32 };\n"
                                 "pub const Aligned = extern struct { x: i32 align(8) };\n"));
            using skl::amc::lang::zig::DeclarationKind;
            const bool ok = module.ok()
                         && module.declarations.size() == 3
                         && module.declarations[0].kind == DeclarationKind::PACKED_STRUCT
                         && module.declarations[0].record.packed
                         && module.declarations[0].record.fields.size() == 2
                         && module.declarations[1].kind == DeclarationKind::UNION
                         && module.declarations[1].record.is_union
                         && module.declarations[2].kind == DeclarationKind::EXTERN_STRUCT
                         && module.declarations[2].record.fields[0].type.text == "i32"
                         && module.declarations[2].record.fields[0].align == 8;
            check(ok, "parser records packed, union and align declarations");
        }

        {
            const skl::amc::lang::zig::SourceModule module =
                skl::amc::lang::zig::parse_source(std::string_view("const s = \"unterminated\n"));
            check(
                !module.ok() && module.errors.size() == 1 && module.errors[0].message == "unterminated string literal",
                "lexer errors surface through the parser");
        }

        {
            const skl::amc::lang::zig::SourceModule module = skl::amc::lang::zig::parse_source(
                std::string_view("const Point = extern struct { x: i32, y: f64 };\n"
                                 "const Handle = opaque {};\n"
                                 "const Ptr = *const Point;\n"
                                 "const Buf = [4]u8;\n"
                                 "const Color = enum(u8) { red, green };\n"
                                 "const Use = extern struct { p: *const Point, buf: [4]u8, c: c_long, n: usize };\n"
                                 "const Node = extern struct { next: *Node, value: i32 };\n"));
            skl::amc::lang::zig::ZigTargetFacts target;
            target.pointer_bits = 64;
            target.c_long_bits = 64;
            const auto layout = skl::amc::lang::zig::compute_layout(module, target);
            bool ok = module.ok() && layout.ok();
            if (ok) {
                const auto &point = layout.types.at("Point");
                ok = point.size == 16
                  && point.align == 8
                  && point.fields.size() == 2
                  && point.fields[0].offset == 0
                  && point.fields[1].offset == 8;
            }
            if (ok) {
                const auto &ptr = layout.types.at("Ptr");
                ok = ptr.size == 8 && ptr.align == 8;
            }
            if (ok) {
                const auto &buf = layout.types.at("Buf");
                ok = buf.size == 4 && buf.align == 1;
            }
            if (ok) {
                const auto &color = layout.types.at("Color");
                ok = color.size == 1 && color.align == 1;
            }
            if (ok) {
                const auto &use = layout.types.at("Use");
                ok = use.size == 32
                  && use.align == 8
                  && use.fields.size() == 4
                  && use.fields[0].offset == 0
                  && use.fields[1].offset == 8
                  && use.fields[2].offset == 16
                  && use.fields[3].offset == 24;
            }
            if (ok) {
                const auto &node = layout.types.at("Node");
                ok = node.size == 16 && node.align == 8 && node.fields[0].offset == 0 && node.fields[1].offset == 8;
            }
            check(ok, "layout computes primitive/pointer/array/enum/extern struct offsets");
        }

        {
            const skl::amc::lang::zig::SourceModule module = skl::amc::lang::zig::parse_source(
                std::string_view("const Use = extern struct { p: *const u8, buf: [4]u8, c: c_long, n: usize };\n"));
            skl::amc::lang::zig::ZigTargetFacts target;
            target.pointer_bits = 64;
            target.c_long_bits = 32;
            const auto layout = skl::amc::lang::zig::compute_layout(module, target);
            const bool ok = module.ok()
                         && layout.ok()
                         && layout.types.at("Use").size == 24
                         && layout.types.at("Use").fields[2].offset == 12
                         && layout.types.at("Use").fields[3].offset == 16;
            check(ok, "c_long and usize follow the target data model");
        }

        {
            const skl::amc::lang::zig::SourceModule module = skl::amc::lang::zig::parse_source(
                std::string_view("const Aligned = extern struct { a: u8, b: u32 align(8) };\n"
                                 "const Pointers = extern struct { opt: ?*u8, many: [*]u8, c: [*c]const u8 };\n"));
            skl::amc::lang::zig::ZigTargetFacts target;
            const auto layout = skl::amc::lang::zig::compute_layout(module, target);
            const auto &aligned = layout.types.at("Aligned");
            const auto &pointers = layout.types.at("Pointers");
            const bool ok = layout.ok()
                         && aligned.fields[1].offset == 8
                         && aligned.size == 16
                         && aligned.align == 8
                         && pointers.size == 24
                         && pointers.fields[0].offset == 0
                         && pointers.fields[1].offset == 8
                         && pointers.fields[2].offset == 16;
            check(ok, "field align(N), optional pointers and C pointers keep their layout");
        }

        {
            const skl::amc::lang::zig::SourceModule module = skl::amc::lang::zig::parse_source(
                std::string_view("const Packed = packed struct { a: u3, b: u5, c: u9 };\n"
                                 "const PackedUnion = packed union { a: u20, b: u20 };\n"
                                 "const ExternUnion = extern union { i: i32, f: f64 };\n"));
            const skl::amc::lang::zig::ZigTargetFacts target;
            const auto layout = skl::amc::lang::zig::compute_layout(module, target);
            const auto &packed = layout.types.at("Packed");
            const auto &packed_union = layout.types.at("PackedUnion");
            const auto &extern_union = layout.types.at("ExternUnion");
            const bool ok = module.ok()
                         && layout.ok()
                         && packed.size == 4
                         && packed.align == 4
                         && packed.bit_size == 17
                         && packed.packed
                         && packed.fields.size() == 3
                         && packed.fields[0].bit_offset == 0
                         && packed.fields[0].bit_width == 3
                         && packed.fields[1].bit_offset == 3
                         && packed.fields[1].bit_width == 5
                         && packed.fields[2].bit_offset == 8
                         && packed.fields[2].bit_width == 9
                         && packed_union.size == 4
                         && packed_union.align == 4
                         && packed_union.packed
                         && packed_union.fields[0].bit_offset == 0
                         && packed_union.fields[0].bit_width == 20
                         && packed_union.fields[1].bit_offset == 0
                         && packed_union.fields[1].bit_width == 20
                         && extern_union.size == 8
                         && extern_union.align == 8
                         && extern_union.is_union
                         && extern_union.fields[0].offset == 0
                         && extern_union.fields[1].offset == 0;
            check(ok, "packed struct/union bit offsets and extern union offsets are computed");
        }

        {
            const skl::amc::lang::zig::ZigTargetFacts target;
            const auto rejected = [&](const char *source) {
                const auto module = skl::amc::lang::zig::parse_source(std::string_view(source));
                const auto layout = skl::amc::lang::zig::compute_layout(module, target);
                return module.errors.empty() && !layout.ok();
            };
            check(rejected("const Bad = extern struct { x: ?i32 };\n"), "optional value types are rejected");
            check(rejected("const Bad = extern struct { s: []u8 };\n"), "slices are rejected");
            check(rejected("const Bad = enum { a, b };\n"), "enums without an explicit tag type are rejected");
            check(rejected("const Bad = union { i: i32 };\n"), "tagged unions are rejected");
            check(rejected("const Bad = packed union { a: u3, b: u5 };\n"),
                "packed union fields must share one bit width");
            check(rejected("const Bad = packed struct { p: *u8 };\n"), "pointers have no packed bit layout");
            check(rejected("const Bad = extern struct { x: Missing };\n"), "unknown types are rejected");
            check(rejected("const Bad = box(i32);\n"), "generic instantiations are rejected");
        }

        {
            const skl::amc::lang::zig::SourceModule source = skl::amc::lang::zig::parse_source(
                std::string_view("const Point = extern struct { x: i32, y: f64 };\n"
                                 "const Handle = opaque {};\n"
                                 "const Node = extern struct { next: *Node, value: i32 };\n"
                                 "const Color = enum(u8) { red, green };\n"
                                 "const Alias = Point;\n"
                                 "pub extern fn add(a: i32, b: i32) callconv(.c) i32;\n"
                                 "pub export fn take(p: *const Point, h: ?*Handle) void { }\n"));
            const skl::amc::lang::zig::ZigTargetFacts target;
            const auto layout = skl::amc::lang::zig::compute_layout(source, target);
            const auto built = skl::amc::lang::zig::build_module(source, layout, target, "zigtest", "1.0");
            const auto find = [&](const char *name) -> const amc::Type * {
                for (const auto &type : built.module.types)
                    if (type.name == name) return &type;
                return nullptr;
            };
            bool ok = source.ok() && layout.ok() && built.ok();
            if (ok) {
                const amc::Type *point = find("Point");
                ok = point != nullptr
                  && point->kind == amc::TypeKind::RECORD
                  && point->size == 16
                  && point->align == 8
                  && point->field_count == 2
                  && built.module.fields[point->field_begin].offset == 0
                  && built.module.fields[point->field_begin + 1].offset == 8;
            }
            if (ok) {
                const amc::Type *handle = find("Handle");
                ok = handle != nullptr && (handle->flags & amc::type_opaque) != 0;
            }
            if (ok) {
                const amc::Type *node = find("Node");
                ok = node != nullptr && node->field_count == 2;
                if (ok) {
                    const amc::Field &next = built.module.fields[node->field_begin];
                    const amc::Type *pointer = nullptr;
                    for (const auto &type : built.module.types)
                        if (type.id == next.type_id) pointer = &type;
                    ok =
                        pointer != nullptr && pointer->kind == amc::TypeKind::POINTER && !built.module.pointees.empty();
                }
            }
            if (ok) {
                const amc::Type *color = find("Color");
                const amc::Type *alias = find("Alias");
                ok = color != nullptr
                  && color->kind == amc::TypeKind::ENUM
                  && color->size == 1
                  && alias != nullptr
                  && alias->kind == amc::TypeKind::ALIAS
                  && alias->size == 16
                  && alias->field_count == 1;
            }
            if (ok) {
                ok = built.module.functions.size() == 2 && built.module.package_name == "zigtest";
                for (const auto &function : built.module.functions) {
                    if (function.name == "add")
                        ok = ok
                          && function.calling_convention == amc::function_cc_c
                          && function.params.size() == 2
                          && function.signature.lo != 0;
                    if (function.name == "take") {
                        const amc::Type *result = nullptr;
                        for (const auto &type : built.module.types)
                            if (type.id == function.return_type) result = &type;
                        ok = ok
                          && result != nullptr
                          && result->kind == amc::TypeKind::PRIMITIVE
                          && (result->primitive_abi & 0XFFU) == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
                    }
                }
            }
            check(ok, "builder produces ABI types, pointees and C ABI functions");
        }

        {
            const skl::amc::lang::zig::SourceModule source = skl::amc::lang::zig::parse_source(
                std::string_view("const Point = extern struct { x: i32, y: f64 };\n"
                                 "fn make(value: i32) Point { return .{ .x = value, .y = 0 }; }\n"));
            const skl::amc::lang::zig::ZigTargetFacts target;
            const auto layout = skl::amc::lang::zig::compute_layout(source, target);
            skl::amc::lang::zig::ZigExposedFunction declaration;
            declaration.name = "make_point";
            declaration.symbol = "zig_make_point";
            declaration.return_type = "*Point";
            declaration.parameter_types = {"i32"};
            const auto built =
                skl::amc::lang::zig::build_module(source, layout, target, "zigtest", "1.0", {declaration});
            bool ok = source.ok() && layout.ok() && built.ok() && built.module.functions.size() == 1;
            if (ok) {
                const amc::Function &function = built.module.functions[0];
                ok = function.name == "make_point"
                  && function.symbol == "zig_make_point"
                  && function.params.size() == 1
                  && function.calling_convention == amc::function_cc_c;
                const amc::Type *result = nullptr;
                for (const auto &type : built.module.types)
                    if (type.id == function.return_type) result = &type;
                ok = ok && result != nullptr && result->kind == amc::TypeKind::POINTER;
            }
            check(ok, "[[zig.expose]] records an explicit C ABI function without a source declaration");
        }

        {
            const skl::amc::lang::zig::SourceModule module = skl::amc::lang::zig::parse_source(
                std::string_view("const Packed = packed struct { a: u3, b: u5, c: u9 };\n"
                                 "const PackedUnion = packed union { a: u20, b: u20 };\n"
                                 "const ExternUnion = extern union { i: i32, f: f64 };\n"));
            const skl::amc::lang::zig::ZigTargetFacts target;
            const auto layout = skl::amc::lang::zig::compute_layout(module, target);
            const auto &packed = layout.types.at("Packed");
            const auto &packed_union = layout.types.at("PackedUnion");
            const auto &extern_union = layout.types.at("ExternUnion");
            const bool ok = module.ok()
                         && layout.ok()
                         && packed.size == 4
                         && packed.align == 4
                         && packed.bit_size == 17
                         && packed.packed
                         && packed.fields.size() == 3
                         && packed.fields[0].bit_offset == 0
                         && packed.fields[0].bit_width == 3
                         && packed.fields[1].bit_offset == 3
                         && packed.fields[1].bit_width == 5
                         && packed.fields[2].bit_offset == 8
                         && packed.fields[2].bit_width == 9
                         && packed_union.size == 4
                         && packed_union.align == 4
                         && packed_union.packed
                         && packed_union.fields[0].bit_offset == 0
                         && packed_union.fields[0].bit_width == 20
                         && packed_union.fields[1].bit_offset == 0
                         && packed_union.fields[1].bit_width == 20
                         && extern_union.size == 8
                         && extern_union.align == 8
                         && extern_union.is_union
                         && extern_union.fields[0].offset == 0
                         && extern_union.fields[1].offset == 0;
            check(ok, "packed struct/union bit offsets and extern union offsets are computed");
        }

        {
            const skl::amc::lang::zig::SourceModule source = skl::amc::lang::zig::parse_source(
                std::string_view("const Bits = packed struct { a: u3, b: u5 };\n"
                                 "const BitsUnion = packed union { a: u20, b: u20 };\n"
                                 "const CUnion = extern union { i: i32, f: f64 };\n"
                                 "pub extern fn use_bits(value: Bits) callconv(.c) u8;\n"));
            const skl::amc::lang::zig::ZigTargetFacts target;
            const auto layout = skl::amc::lang::zig::compute_layout(source, target);
            const auto built = skl::amc::lang::zig::build_module(source, layout, target, "zigtest", "1.0");
            const auto find = [&](const char *name) -> const amc::Type * {
                for (const auto &type : built.module.types)
                    if (type.name == name) return &type;
                return nullptr;
            };
            bool ok = source.ok() && layout.ok() && built.ok();
            if (ok) {
                const amc::Type *bits = find("Bits");
                ok = bits != nullptr
                  && bits->size == 1
                  && bits->align == 1
                  && bits->field_count == 2
                  && (built.module.fields[bits->field_begin].flags & amc::field_bitfield) != 0
                  && (built.module.fields[bits->field_begin + 1].flags & amc::field_bitfield) != 0;
            }
            if (ok) {
                const amc::Type *bits_union = find("BitsUnion");
                ok = bits_union != nullptr && bits_union->size == 4 && bits_union->align == 4;
            }
            if (ok) {
                const amc::Type *c_union = find("CUnion");
                ok = c_union != nullptr && c_union->size == 8 && c_union->align == 8 && c_union->field_count == 0;
            }
            check(ok, "builder keeps packed bit fields and blobs unpacked unions");
        }

        {
            const skl::amc::lang::zig::ZigTargetFacts target;
            const auto rejected = [&](const char *source) {
                const auto parsed = skl::amc::lang::zig::parse_source(std::string_view(source));
                const auto layout = skl::amc::lang::zig::compute_layout(parsed, target);
                const auto built = skl::amc::lang::zig::build_module(parsed, layout, target, "zigtest", "1.0");
                return !built.ok();
            };
            check(rejected("pub extern fn bad(x: i32) callconv(.stdcall) void;\n"),
                "non-C calling conventions are rejected");
            check(rejected("const Bad = union { i: i32 };\n"), "tagged unions are rejected by the builder");
            check(rejected("const Bad = packed union { a: u3, b: u5 };\n"),
                "mismatched packed unions are rejected by the builder");
        }

        std::print("amc-zig-frontend-test: all checks passed\n");
    }};

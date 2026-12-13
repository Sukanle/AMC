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

#include <string_view>

#include <cctype>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace skl::amc::lang::zig {
namespace {

bool is_punctuation(const Token &token, const char *text) {
    return token.kind == TokenKind::PUNCT && token.text == text;
}

bool is_word(const Token &token, const char *text) {
    return (token.kind == TokenKind::IDENTIFIER || token.kind == TokenKind::KEYWORD) && token.text == text;
}

std::string spell_tokens(const std::vector<Token> &tokens, size_t begin, size_t end) {
    static const std::set<std::string> tight_after = {"*", "?", "[", "]", "(", ")", ".", "!", "&"};
    static const std::set<std::string> tight_before = {"]", ")", ",", ";", ".", "}", "("};
    std::string out;
    for (size_t i = begin; i < end; ++i) {
        const std::string text = std::string(tokens[i].text);
        if (!out.empty()) {
            const std::string previous(1, out.back());
            const bool space = !tight_after.count(previous) && !tight_before.count(text);
            if (space) out += ' ';
        }
        out += text;
    }
    return out;
}

uint32_t parse_unsigned(std::string_view text, uint32_t fallback = 0) {
    std::string digits;
    for (const char c : text)
        if (c != '_') digits += c;
    if (digits.empty() || !std::isdigit(static_cast<unsigned char>(digits.front()))) return fallback;
    try {
        const unsigned long value = std::stoul(digits, nullptr, 0);
        if (value > UINT32_MAX) return fallback;
        return static_cast<uint32_t>(value);
    } catch (...) {
        return fallback;
    }
}

class Parser {
public:
    Parser(const std::vector<Token> &tokens, SourceModule &module)
        : tokens(tokens)
        , module(module) {}

    void parse() {
        while (!at_end()) {
            if (accept("pub")) continue;
            if (at("const")) {
                parse_const();
                continue;
            }
            if (at("extern")) {
                take();
                if (!at("fn")) {
                    error("expected `fn` after `extern`");
                    skip_declaration();
                    continue;
                }
                parse_function(false);
                continue;
            }
            if (at("export")) {
                take();
                if (at("extern")) take();
                if (!at("fn")) {
                    error("expected `fn` after `export`");
                    skip_declaration();
                    continue;
                }
                parse_function(true);
                continue;
            }
            if (at("fn")) {
                // A plain fn is a Zig-internal function, not an ABI entry. It is
                // not exported by Zig unless `export`/`@export` is used, so
                // skipping it does not shrink the declared surface. Listing it
                // in `symbols` still fails with the non-ABI reason.
                if (peek(1).kind == TokenKind::IDENTIFIER) {
                    const std::string name = std::string(peek(1).text);
                    module.non_abi_symbols[name] = {
                        "a plain `fn` (`"
                            + name
                            + "`) is not an ABI entry point; use `extern fn`/`export fn` or `[[zig.expose]]`",
                        peek().location};
                }
                skip_declaration();
                continue;
            }
            if (at("test") || at("comptime") || at("usingnamespace") || at("var") || at("threadlocal")) {
                // Not an ABI declaration. `comptime` may contain an @export,
                // which the source frontend cannot evaluate; `[[zig.expose]]`
                // is the explicit escape hatch for such a symbol.
                skip_declaration();
                continue;
            }
            if (at("struct") || at("union") || at("opaque") || at("enum")) {
                error("a top-level type must be declared with `const <Name> = ...`");
                skip_declaration();
                continue;
            }
            error("unsupported top-level construct `" + std::string(peek().text) + "`");
            skip_declaration();
        }
    }

private:
    const std::vector<Token> &tokens;
    SourceModule &module;
    size_t position = 0;

    bool at_end() const { return peek().kind == TokenKind::END; }

    const Token &peek(size_t offset = 0) const {
        const size_t index = position + offset;
        return index < tokens.size() ? tokens[index] : tokens.back();
    }

    Token take() {
        const Token token = peek();
        if (!at_end()) ++position;
        return token;
    }

    bool at(const char *text) const { return peek().kind != TokenKind::END && peek().text == text; }

    bool accept(const char *text) {
        if (!at(text)) return false;
        take();
        return true;
    }

    void error(const std::string &message) { error_at(peek().location, message); }

    void error_at(const SourceLocation &location, const std::string &message) {
        module.errors.push_back(ParseError{message, location});
    }

    void expect(const char *text) {
        if (!accept(text)) error(std::string("expected `") + text + "`");
    }

    // Skip the current declaration up to its `;`, or over a balanced `{...}`.
    void skip_declaration() {
        int braces = 0;
        while (!at_end()) {
            if (braces == 0 && at(";")) {
                take();
                return;
            }
            if (at("{")) {
                ++braces;
                take();
                continue;
            }
            if (at("}")) {
                if (braces > 0) --braces;
                take();
                if (braces == 0) {
                    accept(";");
                    return;
                }
                continue;
            }
            take();
        }
    }

    void skip_braces() {
        if (!accept("{")) return;
        int depth = 1;
        while (!at_end() && depth > 0) {
            if (at("{")) {
                ++depth;
                take();
            } else if (at("}")) {
                --depth;
                take();
            } else {
                take();
            }
        }
    }

    // Collect a type spelling until a top-level stop token. Brackets and
    // parentheses inside the type (arrays, `fn(...)`) do not stop the scan.
    TypeSpelling collect_type(const std::set<std::string> &stops, const char *what) {
        const size_t begin = position;
        int brackets = 0;
        int parentheses = 0;
        while (!at_end()) {
            const Token &token = peek();
            const std::string text = std::string(token.text);
            if (brackets == 0 && parentheses == 0 && stops.contains(text)) break;
            if (text == "[")
                ++brackets;
            else if (text == "]")
                --brackets;
            else if (text == "(")
                ++parentheses;
            else if (text == ")")
                --parentheses;
            take();
        }
        if (begin == position) {
            error(std::string("expected ") + what);
            return TypeSpelling{"", peek().location};
        }
        return TypeSpelling{spell_tokens(tokens, begin, position), tokens[begin].location};
    }

    void parse_const() {
        const SourceLocation location = peek().location;
        take();   // const
        if (peek().kind != TokenKind::IDENTIFIER) {
            error("expected a type name after `const`");
            skip_declaration();
            return;
        }
        const std::string name = std::string(peek().text);
        take();
        if (!accept("=")) {
            error("expected `=` in a top-level `const` declaration");
            skip_declaration();
            return;
        }

        if (at("extern") && is_word(peek(1), "struct")) {
            take();
            take();
            parse_record(DeclarationKind::EXTERN_STRUCT, name, location, false, false);
            return;
        }
        if (at("packed") && is_word(peek(1), "struct")) {
            take();
            take();
            parse_record(DeclarationKind::PACKED_STRUCT, name, location, true, false);
            return;
        }
        if (at("packed") && is_word(peek(1), "union")) {
            take();
            take();
            parse_record(DeclarationKind::UNION, name, location, true, true);
            return;
        }
        if (at("extern") && is_word(peek(1), "union")) {
            take();
            take();
            parse_record(DeclarationKind::UNION, name, location, false, true, true);
            return;
        }
        if (at("union")) {
            take();
            parse_record(DeclarationKind::UNION, name, location, false, true);
            return;
        }
        if (at("opaque")) {
            take();
            parse_opaque(name, location);
            return;
        }
        if (at("enum")) {
            parse_enum(name, location);
            return;
        }
        if (at("struct")) {
            module.non_abi_types[name] = {
                "a plain `struct` (`" + name + "`) has Zig-defined layout and cannot cross the C ABI", location};
            skip_declaration();
            return;
        }

        // Numeric/string constants are values, not types. Do not invent an ABI
        // alias for them.
        const TokenKind kind = peek().kind;
        if (kind == TokenKind::INTEGER
            || kind == TokenKind::FLOAT
            || kind == TokenKind::STRING
            || kind == TokenKind::CHAR
            || kind == TokenKind::MULTILINE_STRING
            || is_punctuation(peek(), ".")
            || kind == TokenKind::BUILTIN) {
            skip_declaration();
            return;
        }

        Declaration declaration;
        declaration.kind = DeclarationKind::ALIAS;
        declaration.name = name;
        declaration.location = location;
        declaration.alias.target = collect_type({";"}, "a type after `=`");
        if (!accept(";")) {
            error("expected `;` after an alias declaration");
            skip_declaration();
            return;
        }
        module.declarations.push_back(std::move(declaration));
    }

    void parse_record(DeclarationKind kind, const std::string &name, const SourceLocation &location, bool packed,
        bool is_union, bool is_extern = false) {
        Declaration declaration;
        declaration.kind = kind;
        declaration.name = name;
        declaration.location = location;
        declaration.record.packed = packed;
        declaration.record.is_union = is_union;
        declaration.record.is_extern = is_extern;

        if (!accept("{")) {
            error("expected `{` in a record declaration");
            skip_declaration();
            return;
        }
        while (!at_end() && !at("}")) {
            if (at("pub")) {
                take();
                continue;
            }
            if (at("comptime") || at("const") || at("fn") || at("usingnamespace")) {
                error("nested declarations inside a record are not supported");
                skip_declaration();
                continue;
            }
            if (peek().kind != TokenKind::IDENTIFIER) {
                error("expected a field name");
                take();
                continue;
            }
            FieldDecl field;
            field.name = std::string(peek().text);
            field.location = peek().location;
            take();
            if (!accept(":")) {
                error("expected `:` after a field name");
                skip_declaration();
                continue;
            }
            field.type = collect_type({",", "}", "align"}, "a field type");
            if (at("align")) {
                take();
                if (!accept("(")) {
                    error("expected `(` after `align`");
                } else {
                    if (peek().kind == TokenKind::INTEGER) field.align = parse_unsigned(peek().text);
                    while (!at_end() && !at(")"))
                        take();
                    accept(")");
                }
            }
            declaration.record.fields.push_back(std::move(field));
            if (!accept(",") && !at("}")) {
                error("expected `,` or `}` after a field");
                skip_declaration();
                break;
            }
        }
        expect("}");
        expect(";");
        module.declarations.push_back(std::move(declaration));
    }

    void parse_opaque(const std::string &name, const SourceLocation &location) {
        Declaration declaration;
        declaration.kind = DeclarationKind::OPAQUE;
        declaration.name = name;
        declaration.location = location;
        if (!accept("{")) {
            error("expected `{` after `opaque`");
            skip_declaration();
            return;
        }
        if (!accept("}")) {
            error("`opaque` must be empty");
            skip_declaration();
            return;
        }
        expect(";");
        module.declarations.push_back(std::move(declaration));
    }

    void parse_enum(const std::string &name, const SourceLocation &location) {
        Declaration declaration;
        declaration.kind = DeclarationKind::ENUM;
        declaration.name = name;
        declaration.location = location;
        take();   // enum
        if (accept("(")) {
            const size_t begin = position;
            while (!at_end() && !at(")"))
                take();
            declaration.enumeration.underlying = spell_tokens(tokens, begin, position);
            expect(")");
        }
        if (!accept("{")) {
            error("expected `{` in an enum declaration");
            skip_declaration();
            return;
        }
        while (!at_end() && !at("}")) {
            if (peek().kind != TokenKind::IDENTIFIER) {
                error("expected an enumerator name");
                take();
                continue;
            }
            declaration.enumeration.enumerators.push_back(std::string(peek().text));
            take();
            if (accept("=")) {
                // The ABI does not retain enumerator values; skip the expression
                // up to the separator.
                int depth = 0;
                while (!at_end()) {
                    if (depth == 0 && (at(",") || at("}"))) break;
                    if (at("(") || at("["))
                        ++depth;
                    else if ((at(")") || at("]")) && depth > 0)
                        --depth;
                    take();
                }
            }
            if (!accept(",") && !at("}")) {
                error("expected `,` or `}` after an enumerator");
                skip_declaration();
                break;
            }
        }
        expect("}");
        expect(";");
        module.declarations.push_back(std::move(declaration));
    }

    void parse_function(bool exported) {
        const SourceLocation location = peek().location;
        take();   // fn
        if (peek().kind != TokenKind::IDENTIFIER) {
            error("expected a function name");
            skip_declaration();
            return;
        }
        Declaration declaration;
        declaration.kind = exported ? DeclarationKind::EXPORT_FN : DeclarationKind::EXTERN_FN;
        declaration.name = std::string(peek().text);
        declaration.location = location;
        declaration.function.exported = exported;
        take();

        if (!accept("(")) {
            error("expected `(` after a function name");
            skip_declaration();
            return;
        }
        while (!at_end() && !at(")")) {
            if (at("...")) {
                error("variadic functions are not supported");
                take();
                continue;
            }
            if (peek().kind != TokenKind::IDENTIFIER) {
                error("expected a parameter name");
                take();
                continue;
            }
            ParameterDecl parameter;
            parameter.name = std::string(peek().text);
            parameter.location = peek().location;
            take();
            if (!accept(":")) {
                error("expected `:` after a parameter name");
                skip_declaration();
                return;
            }
            parameter.type = collect_type({",", ")"}, "a parameter type");
            declaration.function.parameters.push_back(std::move(parameter));
            if (!accept(",") && !at(")")) {
                error("expected `,` or `)` after a parameter");
                skip_declaration();
                return;
            }
        }
        expect(")");

        if (at("callconv")) {
            take();
            if (accept("(")) {
                const size_t begin = position;
                while (!at_end() && !at(")"))
                    take();
                declaration.function.callconv = spell_tokens(tokens, begin, position);
                // `callconv(.c)` is recorded as `c`.
                if (!declaration.function.callconv.empty() && declaration.function.callconv.front() == '.')
                    declaration.function.callconv.erase(0, 1);
                expect(")");
            } else {
                error("expected `(` after `callconv`");
            }
        }

        declaration.function.return_type = collect_type({";", "{"}, "a return type");
        if (exported) {
            if (at("{")) {
                skip_braces();
            } else if (!accept(";")) {
                error("expected a function body or `;`");
            }
        } else {
            expect(";");
        }
        module.declarations.push_back(std::move(declaration));
    }
};

}   // namespace

SourceModule parse_source(std::string_view source, std::string_view file) {
    LexResult lexed = lex_source(source, file);
    SourceModule module;
    for (const auto &error : lexed.errors)
        module.errors.push_back(ParseError{error.message, error.location});
    Parser parser(lexed.tokens, module);
    parser.parse();
    return module;
}

}   // namespace skl::amc::lang::zig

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
#include <utility>
#include <cstdint>

#include <cctype>
#include <string>
#include <vector>

namespace skl::amc::lang::zig {
namespace {

bool is_ident_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool is_ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
bool is_digit(char c) { return std::isdigit(static_cast<unsigned char>(c)); }

bool is_keyword(std::string_view text) {
    static const char * const keywords[] = {"addrspace", "align", "allowzero", "and", "anyframe", "anytype", "asm",
        "async", "await", "break", "callconv", "catch", "comptime", "const", "continue", "defer", "else", "enum",
        "errdefer", "error", "export", "extern", "fn", "for", "if", "inline", "linksection", "noalias", "noinline",
        "nosuspend", "opaque", "or", "orelse", "packed", "pub", "resume", "return", "struct", "suspend", "switch",
        "test", "threadlocal", "try", "union", "unreachable", "usingnamespace", "var", "volatile", "while"};
    for (const char *keyword : keywords)
        if (text == keyword) return true;
    return false;
}

// Longest match first; the lexer walks this table in order.
const char * const kPunctuation[] = {
    "<<=",
    ">>=",
    "...",
    "==",
    "!=",
    "<=",
    ">=",
    "<<",
    ">>",
    "+=",
    "-=",
    "*=",
    "/=",
    "%=",
    "&=",
    "|=",
    "^=",
    "&&",
    "||",
    "++",
    "**",
    "=>",
    "->",
    "..",
    ".*",
    ".?",
    "&",
    "|",
    "~",
    "^",
    "!",
    "?",
    "=",
    "<",
    ">",
    "+",
    "-",
    "*",
    "/",
    "%",
    "(",
    ")",
    "[",
    "]",
    "{",
    "}",
    ",",
    ";",
    ":",
    ".",
};

}   // namespace

const char *token_kind_name(TokenKind kind) {
    switch (kind) {
        case TokenKind::IDENTIFIER:       return "identifier";
        case TokenKind::KEYWORD:          return "keyword";
        case TokenKind::BUILTIN:          return "builtin";
        case TokenKind::INTEGER:          return "integer";
        case TokenKind::FLOAT:            return "float";
        case TokenKind::CHAR:             return "char";
        case TokenKind::STRING:           return "string";
        case TokenKind::MULTILINE_STRING: return "multiline-string";
        case TokenKind::PUNCT:            return "punct";
        case TokenKind::END:              return "end";
    }
    return "unknown";
}

LexResult lex_source(std::string_view source, std::string_view file) {
    LexResult result;
    const size_t n = source.size();
    size_t i = 0;
    uint32_t line = 1;
    uint32_t column = 1;

    const auto advance = [&](size_t count) {
        for (size_t step = 0; step < count && i < n; ++step) {
            if (source[i] == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
            ++i;
        }
    };
    const auto location = [&]() { return SourceLocation{file, static_cast<uint32_t>(i), line, column}; };
    const auto report = [&](const SourceLocation &at, std::string message) {
        result.errors.push_back(LexError{std::move(message), at});
    };
    const auto push = [&](TokenKind kind, size_t start, const SourceLocation &at) {
        result.tokens.push_back(Token{kind, source.substr(start, i - start), at});
    };

    while (i < n) {
        const char c = source[i];

        if (std::isspace(static_cast<unsigned char>(c))) {
            advance(1);
            continue;
        }

        // Comments are skipped. Zig block comments do not nest.
        if (c == '/' && i + 1 < n && source[i + 1] == '/') {
            while (i < n && source[i] != '\n')
                advance(1);
            continue;
        }
        if (c == '/' && i + 1 < n && source[i + 1] == '*') {
            const SourceLocation at = location();
            advance(2);
            bool closed = false;
            while (i + 1 < n) {
                if (source[i] == '*' && source[i + 1] == '/') {
                    advance(2);
                    closed = true;
                    break;
                }
                advance(1);
            }
            if (!closed) report(at, "unterminated block comment");
            continue;
        }

        // Multiline string literal: `\\` starts a line; the following lines are
        // part of the token while they begin with `\\` after indentation.
        if (c == '\\' && i + 1 < n && source[i + 1] == '\\') {
            const SourceLocation at = location();
            const size_t start = i;
            while (i < n && source[i] != '\n')
                advance(1);
            while (i < n) {
                size_t next = i + 1;
                while (next < n && (source[next] == ' ' || source[next] == '\t' || source[next] == '\r'))
                    ++next;
                if (!(next + 1 < n && source[next] == '\\' && source[next + 1] == '\\')) break;
                advance(next - i);   // newline + indentation
                while (i < n && source[i] != '\n')
                    advance(1);
            }
            push(TokenKind::MULTILINE_STRING, start, at);
            continue;
        }

        // `@"..."` is an escaped identifier; `@name` is a builtin.
        if (c == '@') {
            const SourceLocation at = location();
            if (i + 1 < n && source[i + 1] == '"') {
                const size_t start = i;
                advance(2);
                bool closed = false;
                while (i < n) {
                    if (source[i] == '\\' && i + 1 < n) {
                        advance(2);
                        continue;
                    }
                    if (source[i] == '"') {
                        advance(1);
                        closed = true;
                        break;
                    }
                    if (source[i] == '\n') break;
                    advance(1);
                }
                if (!closed) report(at, "unterminated escaped identifier");
                push(TokenKind::IDENTIFIER, start, at);
                continue;
            }
            if (i + 1 < n && is_ident_start(source[i + 1])) {
                const size_t start = i;
                advance(2);
                while (i < n && is_ident_char(source[i]))
                    advance(1);
                push(TokenKind::BUILTIN, start, at);
                continue;
            }
            const size_t start = i;
            advance(1);
            push(TokenKind::PUNCT, start, at);
            continue;
        }

        if (is_ident_start(c)) {
            const SourceLocation at = location();
            const size_t start = i;
            while (i < n && is_ident_char(source[i]))
                advance(1);
            const std::string_view text = source.substr(start, i - start);
            push(is_keyword(text) ? TokenKind::KEYWORD : TokenKind::IDENTIFIER, start, at);
            continue;
        }

        if (is_digit(c)) {
            const SourceLocation at = location();
            const size_t start = i;
            bool is_float = false;
            if (c == '0'
                && i + 1 < n
                && (source[i + 1] == 'x'
                    || source[i + 1] == 'X'
                    || source[i + 1] == 'o'
                    || source[i + 1] == 'O'
                    || source[i + 1] == 'b'
                    || source[i + 1] == 'B')) {
                advance(2);
                while (i < n) {
                    const char d = source[i];
                    if (is_ident_char(d)) {
                        if (d == 'p' || d == 'P') is_float = true;
                        advance(1);
                    } else if (d == '.') {
                        is_float = true;
                        advance(1);
                    } else if ((d == '+' || d == '-') && i > 0 && (source[i - 1] == 'p' || source[i - 1] == 'P')) {
                        advance(1);
                    } else {
                        break;
                    }
                }
            } else {
                while (i < n && (is_digit(source[i]) || source[i] == '_'))
                    advance(1);
                if (i + 1 < n && source[i] == '.' && source[i + 1] != '.') {
                    is_float = true;
                    advance(1);
                    while (i < n && (is_digit(source[i]) || source[i] == '_'))
                        advance(1);
                }
                if (i < n && (source[i] == 'e' || source[i] == 'E')) {
                    is_float = true;
                    advance(1);
                    if (i < n && (source[i] == '+' || source[i] == '-')) advance(1);
                    while (i < n && (is_digit(source[i]) || source[i] == '_'))
                        advance(1);
                }
            }
            push(is_float ? TokenKind::FLOAT : TokenKind::INTEGER, start, at);
            continue;
        }

        if (c == '"') {
            const SourceLocation at = location();
            const size_t start = i;
            advance(1);
            bool closed = false;
            while (i < n) {
                if (source[i] == '\\' && i + 1 < n) {
                    advance(2);
                    continue;
                }
                if (source[i] == '"') {
                    advance(1);
                    closed = true;
                    break;
                }
                if (source[i] == '\n') break;
                advance(1);
            }
            if (!closed) report(at, "unterminated string literal");
            push(TokenKind::STRING, start, at);
            continue;
        }

        if (c == '\'') {
            const SourceLocation at = location();
            const size_t start = i;
            advance(1);
            bool closed = false;
            while (i < n) {
                if (source[i] == '\\' && i + 1 < n) {
                    advance(2);
                    continue;
                }
                if (source[i] == '\'') {
                    advance(1);
                    closed = true;
                    break;
                }
                if (source[i] == '\n') break;
                advance(1);
            }
            if (!closed) report(at, "unterminated character literal");
            push(TokenKind::CHAR, start, at);
            continue;
        }

        bool matched = false;
        for (const char *punct : kPunctuation) {
            const std::string_view candidate(punct);
            if (source.substr(i).starts_with(candidate)) {
                const SourceLocation at = location();
                const size_t start = i;
                advance(candidate.size());
                push(TokenKind::PUNCT, start, at);
                matched = true;
                break;
            }
        }
        if (matched) continue;

        const SourceLocation at = location();
        advance(1);
        report(at, std::string("unexpected character '") + c + "'");
    }

    result.tokens.push_back(Token{TokenKind::END, std::string_view(), location()});
    return result;
}

}   // namespace skl::amc::lang::zig

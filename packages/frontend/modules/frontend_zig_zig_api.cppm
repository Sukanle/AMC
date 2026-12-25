// Interface partition `zig_zig_api` of skl.amc.frontend.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.frontend:zig_zig_api;
import std.compat;

import skl.amc.core;
import skl.amc.lang;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::lang::zig {

// Z0 of the Zig source frontend: a lexer with tokens and source locations.
// The tokens are non-owning views into the source buffer, which must outlive the
// result. Parsing, layout and the ABI builder are later stages.

enum class TokenKind : uint32_t {
    IDENTIFIER = 0,
    KEYWORD,
    BUILTIN,
    INTEGER,
    FLOAT,
    CHAR,
    STRING,
    MULTILINE_STRING,
    PUNCT,
    END,
};

const char *token_kind_name(TokenKind kind);

struct SourceLocation {
    // The source file name; empty when the caller did not provide one. Like the
    // token text, this is a non-owning view.
    std::string_view file;
    uint32_t offset = 0;
    uint32_t line = 1;
    uint32_t column = 1;
};

struct Token {
    TokenKind kind = TokenKind::END;
    std::string_view text;
    SourceLocation location;
};

struct LexError {
    std::string message;
    SourceLocation location;
};

struct LexResult {
    std::vector<Token> tokens;
    std::vector<LexError> errors;

    bool ok() const { return errors.empty(); }
};

// Tokenize a Zig source buffer. Comments and whitespace are skipped; a trailing
// END token is always present so parsers can look ahead without bounds checks.
// `file` is attached to every token and diagnostic location; it must outlive the
// result.
LexResult lex_source(std::string_view source, std::string_view file = {});

// Z1 declaration discovery. The parser records the FFI-relevant declarations
// with source locations; layout, ABI identity and function signatures are
// later stages. Unsupported top-level constructs produce a diagnostic instead
// of being skipped silently.

enum class DeclarationKind : uint32_t {
    EXTERN_STRUCT,
    PACKED_STRUCT,
    UNION,
    OPAQUE,
    ENUM,
    ALIAS,
    EXTERN_FN,
    EXPORT_FN,
    PLAIN_FN,
};

struct TypeSpelling {
    std::string text;
    SourceLocation location;
};

struct FieldDecl {
    std::string name;
    TypeSpelling type;
    uint32_t align = 0;   // `align(N)`; 0 means unspecified
    SourceLocation location;
};

struct ParameterDecl {
    std::string name;
    TypeSpelling type;
    SourceLocation location;
};

struct RecordDecl {
    bool packed = false;
    bool is_union = false;
    bool is_extern = false;
    std::vector<FieldDecl> fields;
};

struct EnumDecl {
    std::string underlying;   // empty when the source omits `enum(<type>)`
    std::vector<std::string> enumerators;
};

struct AliasDecl {
    TypeSpelling target;
};

struct FunctionDecl {
    std::vector<ParameterDecl> parameters;
    TypeSpelling return_type;
    std::string callconv;   // `c` when the source writes `callconv(.c)`
    bool exported = false;
};

struct Declaration {
    DeclarationKind kind = DeclarationKind::ALIAS;
    std::string name;
    SourceLocation location;
    RecordDecl record;
    EnumDecl enumeration;
    AliasDecl alias;
    FunctionDecl function;
    // Source comment annotations: `// @amc(expose)`, `// @abix(expose,
    // name = "...")` and contract annotations `// @abix(owned|contract|error|
    // error-set|interface|implements, ...)` immediately above the declaration.
    bool source_exposed = false;
    bool source_uses_abix = false;
    bool has_expose_name = false;
    std::string expose_name;
    SourceLocation marker_location;
    bool is_pub = false;

    struct AnnotationArg {
        enum class Kind : uint32_t {
            STRING,
            INTEGER,
            BOOLEAN,
            ARRAY,
            TABLE_ARRAY,
        };
        struct Field {
            std::string name;
            Kind kind = Kind::STRING;
            std::string value;
        };
        std::string name;
        Kind kind = Kind::STRING;
        std::string value;
        std::vector<std::string> items;
        std::vector<std::vector<Field>> tables;
    };
    struct ContractAnnotation {
        std::string ns;     // abix
        std::string kind;   // owned | contract | error | error-set | interface | implements
        SourceLocation location;
        std::vector<AnnotationArg> args;
    };
    std::vector<ContractAnnotation> contract_annotations;
};

struct ParseError {
    std::string message;
    SourceLocation location;
};

struct SourceModule {
    struct NonAbiDecl {
        std::string reason;
        SourceLocation location;
    };

    std::vector<Declaration> declarations;
    std::vector<ParseError> errors;
    // Non-ABI declarations that were deliberately skipped (for example a plain
    // `struct`, whose layout Zig defines). They are not part of the artifact;
    // selecting one from `symbols` or referencing it from an ABI declaration is
    // still an error, and the diagnostic uses this reason instead of
    // "unknown type".
    std::map<std::string, NonAbiDecl> non_abi_types;
    std::map<std::string, NonAbiDecl> non_abi_symbols;

    bool ok() const { return errors.empty(); }
};

SourceModule parse_source(std::string_view source, std::string_view file = {});

// Z2 layout: resolve the parsed type spellings against the recorded target and
// compute C ABI size/align/offset for primitives, pointers, arrays, extern
// structs, packed structs/unions and extern unions. Zig-defined plain structs
// are not ABI types and are rejected when referenced.

struct ZigTargetFacts {
    uint32_t arch = 0;
    uint32_t os = 0;
    uint32_t target_abi = 0;
    uint32_t pointer_bits = 64;   // AMC supports 64-bit targets only
    uint32_t c_long_bits = 64;    // LP64 by default; 32 on LLP64
    bool little_endian = true;
};

struct ZigFieldLayout {
    std::string name;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint32_t align = 1;
    uint32_t bit_offset = 0;
    uint32_t bit_width = 0;
    SourceLocation location;
};

struct ZigTypeLayout {
    uint64_t size = 0;
    uint32_t align = 1;
    uint32_t bit_size = 0;
    bool packed = false;
    bool is_union = false;
    std::vector<ZigFieldLayout> fields;
};

struct ZigLayoutResult {
    std::map<std::string, ZigTypeLayout> types;
    std::vector<ParseError> errors;

    bool ok() const { return errors.empty(); }
};

ZigLayoutResult compute_layout(const SourceModule &module, const ZigTargetFacts &target = {});

// An explicit ABI function from `[[zig.bring]]`. The Zig frontend parses only
// the provable FFI subset; this states the concrete C signature of a symbol
// that the listed files cannot declare (for example a `comptime` `@export`).
struct ZigExposedFunction {
    std::string name;
    std::string symbol;        // empty = name
    std::string return_type;   // empty = void
    std::vector<std::string> parameter_types;
};

// Zig source + `.abic.toml` -> ABIX artifact. This is the provider entry point;
// layout and the ABI builder are separate so tests and the oracle can exercise
// them without writing an artifact.
int run_frontend(const char *config_path, const char *output_path);

}   // namespace skl::amc::lang::zig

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
#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Private/Support/File.h"
#include "SKL/AMC/Support/OwnerLayout.h"
#include "SKL/AMC/Core/Reflect.h"
#include "SKL/AMC/Version.h"

#include <algorithm>
#include <string.h>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <fmt/format.h>

namespace skl::amc {
namespace {

struct Hash128Hash {
    size_t operator()(Hash128 value) const noexcept {
        return static_cast<size_t>(value.lo ^ (value.hi * 0x9e3779b97f4a7c15ULL));
    }
};

// `.abix` container generation. ABIX owns the number
// (`SKL/ABIX/Util/Version.h`): the packed semver restarted at 0.4.0, so the
// previous `u16` counter (1-5) is neither written nor read.
constexpr uint32_t kFormatVersion = SKL_ABIX_FORMAT_VERSION;
constexpr uint16_t kHashAlgorithm = 0;
constexpr uint16_t kHeaderReserved = 0;
constexpr uint32_t kHeaderSize = 24;
constexpr uint32_t kDirectoryEntrySize = 24;
constexpr uint32_t kIdentityEntrySize = 52;
constexpr uint32_t kTypeEntrySize = 72;
constexpr uint32_t kFieldEntrySize = 48;
constexpr uint32_t kFunctionEntrySize = 72;
constexpr uint32_t kFunctionSymbolEntrySize = 8;   // name_offset(4) + name_length(4)
constexpr uint32_t kTypeElementEntrySize = 20;     // type_index(4) + element TypeID(16)
constexpr uint32_t kTypeStringEntrySize = 12;      // type_index(4) + encoding(4) + flags(4)
constexpr uint32_t kCallAbiEntrySize = 40;         // signature(16) + target(4) + reserved(4) + digest(16)
constexpr uint32_t kParameterEntrySize = 28;
constexpr uint32_t kSymbolEntrySize = 16;
constexpr uint32_t kHashDescriptorEntrySize = 16;
constexpr uint32_t kHashRecordEntrySize = 32;
constexpr uint32_t kCompatibilityEntrySize = 44;
constexpr uint32_t kMapEntrySize = 60;
constexpr uint32_t kMapOperationEntrySize = 40;
constexpr uint32_t kSourceEntrySize = 32;     // type_id(16) + file_offset(4) + line(4) + column(4) + reserved(4)
constexpr uint32_t kOwnedEntrySize = 52;      // type_id(16) + create(16) + destroy(16) + flags(4)
constexpr uint32_t kContractEntrySize = 32;   // target(4) + target_index(4) + mode(4) + flags(4) + release(16)
constexpr uint32_t kErrorEntrySize = 56;   // function(4) + status_source(4) + status_param(4) + success(8) + value(4) +
                                           // flags(4) + domain(8) + condition(4) + error_set(16)
constexpr uint32_t kErrorSetEntrySize =
    48;   // id(16) + name_off(4) + name_len(4) + domain(8) + condition(4) + flags(4) + code_begin(4) + code_count(4)
constexpr uint32_t kErrorCodeEntrySize =
    36;   // set_id(16) + name_off(4) + name_len(4) + value(4) + condition(4) + flags(4)
constexpr uint32_t kPlatformEntrySize = 8;   // pointer_bits(4) + endianness(4)
constexpr uint32_t kLoweringEntrySize =
    52;   // type_id(16) + contract_type(16) + kind(4) + status(4) + reason(4) + ptr(4) + len(4)
constexpr uint32_t kPointeeEntrySize = 36;         // pointer(16) + pointee(16) + flags(4)
constexpr uint32_t kViewAdapterEntrySize = 64;     // source(16) + target(16) + data(16) + size(16)
constexpr uint32_t kRangeAdapterEntrySize = 48;    // source(16) + size(16) + at(16)
constexpr uint32_t kInstantiationEntrySize = 32;   // request(16) + type(16)
constexpr uint32_t kInterfaceEntrySize =
    40;   // id(16) + name_off(4) + name_len(4) + version(4) + method_begin(4) + method_count(4) + flags(4)
constexpr uint32_t kInterfaceMethodEntrySize =
    72;   // interface_id(16) + name_off(4) + name_len(4) + signature(16) + return(16) + param_begin(4) +
          // param_count(4) + slot(4) + flags(4)
constexpr uint32_t kImplementationEntrySize = 44;   // interface_id(16) + concrete_type(16) + binding_begin(4) +
                                                    // binding_count(4) + flags(4)
constexpr uint32_t kMethodBindingEntrySize =
    56;   // interface_id(16) + method_signature(16) + native(16) + slot(4) + flags(4)

enum Section : uint32_t {
    STRINGS = 1,
    IDENTITY,
    TYPES,
    FIELDS,
    FUNCTIONS,
    PARAMETERS,
    SYMBOLS,
    HASH_DESCRIPTOR,
    HASH_RECORDS,
    COMPATIBILITY,
    MAPS,
    MAP_OPERATIONS,
    TARGET,
    SOURCES,
    OWNED,
    CONTRACTS,
    ERRORS,
    PLATFORM,
    LOWERING,
    POINTEES,
    VIEW_ADAPTERS,
    RANGE_ADAPTERS,
    INSTANTIATIONS,
    INTERFACES,
    INTERFACE_METHODS,
    IMPLEMENTATIONS,
    METHOD_BINDINGS,
    LAYOUT_ENCODING,
    ERROR_SETS,
    ERROR_CODES,
    TYPE_ELEMENTS,
    CALL_ABI,
    FUNCTION_SYMBOLS,
    TYPE_STRINGS,
    VALIDATION
};

constexpr uint32_t section_required = 1u << 0;

struct SectionData {
    uint32_t id;
    uint32_t count;
    uint32_t entry_size;
    uint32_t flags;
    std::vector<uint8_t> bytes;
};

struct DirectoryEntry {
    uint32_t offset, byte_length, count, entry_size, flags;
};

void put_u16(std::vector<uint8_t> &bytes, uint16_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8));
}
void put_u32(std::vector<uint8_t> &bytes, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        bytes.push_back(static_cast<uint8_t>(value >> (i * 8)));
}
void put_u64(std::vector<uint8_t> &bytes, uint64_t value) {
    for (int i = 0; i < 8; ++i)
        bytes.push_back(static_cast<uint8_t>(value >> (i * 8)));
}
void put_hash(std::vector<uint8_t> &bytes, Hash128 value) {
    put_u64(bytes, value.lo);
    put_u64(bytes, value.hi);
}

bool read_u16(const std::vector<uint8_t> &bytes, size_t &offset, uint16_t &value, std::string &error) {
    if (offset > bytes.size() || bytes.size() - offset < 2) {
        error = "truncated u16";
        return false;
    }
    value = static_cast<uint16_t>(bytes[offset]) | (static_cast<uint16_t>(bytes[offset + 1]) << 8);
    offset += 2;
    return true;
}
bool read_u32(const std::vector<uint8_t> &bytes, size_t &offset, uint32_t &value, std::string &error) {
    if (offset > bytes.size() || bytes.size() - offset < 4) {
        error = "truncated u32";
        return false;
    }
    value = 0;
    for (int i = 0; i < 4; ++i)
        value |= static_cast<uint32_t>(bytes[offset++]) << (i * 8);
    return true;
}
bool read_u64(const std::vector<uint8_t> &bytes, size_t &offset, uint64_t &value, std::string &error) {
    if (offset > bytes.size() || bytes.size() - offset < 8) {
        error = "truncated u64";
        return false;
    }
    value = 0;
    for (int i = 0; i < 8; ++i)
        value |= static_cast<uint64_t>(bytes[offset++]) << (i * 8);
    return true;
}
bool read_hash(const std::vector<uint8_t> &bytes, size_t &offset, Hash128 &value, std::string &error) {
    return read_u64(bytes, offset, value.lo, error) && read_u64(bytes, offset, value.hi, error);
}

bool in_bounds(uint32_t offset, uint32_t size, size_t total_size) {
    return offset <= total_size && size <= total_size - offset;
}
bool table_size_matches(uint32_t byte_length, uint32_t count, uint32_t entry_size) {
    if (entry_size == 0) return true;
    const uint64_t size = static_cast<uint64_t>(count) * entry_size;
    return size <= std::numeric_limits<uint32_t>::max() && byte_length == size;
}
std::string hash_key(Hash128 value) { return std::to_string(value.lo) + ":" + std::to_string(value.hi); }
bool valid_type_kind(uint32_t value) { return value <= static_cast<uint32_t>(TypeKind::ALIAS); }
bool valid_symbol_kind(uint32_t value) { return value <= static_cast<uint32_t>(SymbolKind::FUNC); }
bool valid_hash_kind(uint32_t value) { return value <= static_cast<uint32_t>(HashKind::SIGNATURE); }
bool valid_hash_target(uint32_t value) { return value <= static_cast<uint32_t>(HashTargetKind::FUNC); }
bool valid_compatibility(uint32_t value) { return value <= static_cast<uint32_t>(CompatibilityKind::INCOMP); }
bool valid_map_opcode(uint8_t value) { return value <= static_cast<uint8_t>(MapOpcode::SKIP_FIELD); }
// `void` is a first-class primitive with no size. It is valid as a function
// return type, so the size/align checks below deliberately skip it.
bool is_void_type(const Type &type) {
    return type.kind == TypeKind::PRIMITIVE
        && (type.primitive_abi & 0xffu) == static_cast<uint32_t>(PrimitiveABIKind::AMC_VOID);
}

}   // namespace

bool operator==(Hash128 lhs, Hash128 rhs) { return lhs.lo == rhs.lo && lhs.hi == rhs.hi; }

namespace {
// The `lo` seed is the standard FNV-1a 64 offset basis, shared with
// SKL/ABIX/Util/Hash.h (`fnv1a_offset_basis`). The `hi` seed is the FNV prime and
// the `hi` multiplier is XXH64's PRIME64_2. These values are a cross-tool
// contract: changing any of them changes every AMC-derived identity.
constexpr uint64_t kFnv1aOffsetBasis = 14'695'981'039'346'656'037ULL;
constexpr uint64_t kFnv1aPrime = 1'099'511'628'211ULL;
constexpr uint64_t kCanonicalHiPrime = 14'029'467'366'897'019'727ULL;
}   // namespace

Hash128 hash_text(std::string_view text, uint64_t domain) {
    uint64_t lo = kFnv1aOffsetBasis ^ domain;
    uint64_t hi = kFnv1aPrime + domain;
    for (unsigned char c : text) {
        lo = (lo ^ c) * kFnv1aPrime;
        hi = (hi ^ (c + 31)) * kCanonicalHiPrime;
    }
    return {lo, hi};
}

namespace {

const Type *find_layout_type(const ABIModule &module, Hash128 id) {
    for (const auto &candidate : module.types)
        if (candidate.id == id) return &candidate;
    return nullptr;
}

bool layout_stack_contains(const std::vector<Hash128> &stack, Hash128 id) {
    for (const auto &entry : stack)
        if (entry == id) return true;
    return false;
}

void append_u16(std::vector<uint8_t> &bytes, uint16_t value) {
    bytes.push_back(static_cast<uint8_t>(value >> 8));
    bytes.push_back(static_cast<uint8_t>(value));
}

void append_u32(std::vector<uint8_t> &bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value >> 24));
    bytes.push_back(static_cast<uint8_t>(value >> 16));
    bytes.push_back(static_cast<uint8_t>(value >> 8));
    bytes.push_back(static_cast<uint8_t>(value));
}

void append_u64(std::vector<uint8_t> &bytes, uint64_t value) {
    append_u32(bytes, static_cast<uint32_t>(value >> 32));
    append_u32(bytes, static_cast<uint32_t>(value));
}

void append_hash(std::vector<uint8_t> &bytes, Hash128 value) {
    append_u64(bytes, value.lo);
    append_u64(bytes, value.hi);
}

Hash128 structural_layout_hash(const ABIModule &module, const Type &type, std::vector<Hash128> &stack);

void append_layout_encoding(const ABIModule &module, const Type &type, const std::vector<Field> &fields,
    std::vector<uint8_t> &bytes, std::vector<Hash128> &stack) {
    constexpr char magic[] = "ABIX-CLE";
    bytes.insert(bytes.end(), magic, magic + sizeof(magic) - 1);
    append_u16(bytes, canonical_layout_version);
    append_u32(bytes, module.arch);
    append_u32(bytes, module.os);
    append_u32(bytes, module.target_abi);
    append_u32(bytes, module.compiler);
    // CLE v2 is structural: the nominal TypeID is deliberately absent.
    append_u32(bytes, static_cast<uint32_t>(type.kind));
    append_u32(bytes, type.primitive_abi);
    append_u32(bytes, type.size);
    append_u32(bytes, type.align);
    append_u32(bytes, type.array_count);
    append_u32(bytes, type.field_count);
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = fields[i];
        Hash128 field_layout{};
        if (const Type *field_type = find_layout_type(module, field.type_id))
            field_layout = structural_layout_hash(module, *field_type, stack);
        append_hash(bytes, field_layout);
        append_u32(bytes, field.offset);
        append_u32(bytes, field.flags & 0xFFFF0003u);   // ABI-relevant flags only
    }
}

Hash128 layout_hash_with_fields(
    const ABIModule &module, const Type &type, const std::vector<Field> &fields, std::vector<Hash128> &stack) {
    // By-value recursion is invalid C++, but a malformed artifact or a
    // self-referential alias must not overflow the stack.
    if (layout_stack_contains(stack, type.id)) return hash_text("CLE-cycle", canonical_layout_domain);
    stack.push_back(type.id);
    std::vector<uint8_t> bytes;
    bytes.reserve(50 + fields.size() * 24);
    append_layout_encoding(module, type, fields, bytes, stack);
    stack.pop_back();
    return hash_text(
        std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), canonical_layout_domain);
}

Hash128 structural_layout_hash(const ABIModule &module, const Type &type, std::vector<Hash128> &stack) {
    std::vector<Field> fields;
    fields.reserve(type.field_count);
    for (uint32_t i = 0; i < type.field_count; ++i)
        fields.push_back(module.fields[type.field_begin + i]);
    return layout_hash_with_fields(module, type, fields, stack);
}

}   // namespace

Hash128 pointer_type_id(Hash128 pointee, bool is_const) {
    std::string key = "ptr:" + std::to_string(pointee.lo) + ":" + std::to_string(pointee.hi);
    key += is_const ? ":const" : ":mut";
    return hash_text(key, 0x54595045);
}

namespace {

struct TextEncodingName {
    const char *name;
    uint32_t encoding;
};

// Canonical ABIX-STD typed-view names. This is deliberately an exact table,
// not a prefix match: only the names ABIX defines carry a type-level encoding.
// `abix_str8/16/32` and `abix_str_utf8` are dynamic views and are absent.
constexpr TextEncodingName kTextEncodingNames[] = {
    {         "abix_text_utf8",  0},
    {      "abix_text_utf16le",  1},
    {      "abix_text_utf16be",  2},
    {      "abix_text_utf32le",  3},
    {      "abix_text_utf32be",  4},
    {        "abix_text_ascii",  5},
    {       "abix_text_cp1252",  6},
    {          "abix_text_gbk",  7},
    {         "abix_text_big5",  8},
    {        "abix_text_cp932",  9},
    {       "abix_text_euc_jp", 10},
    {        "abix_text_cp949", 11},
    {   "abix_owned_text_utf8",  0},
    {"abix_owned_text_utf16le",  1},
    {"abix_owned_text_utf16be",  2},
    {"abix_owned_text_utf32le",  3},
    {"abix_owned_text_utf32be",  4},
    {  "abix_owned_text_ascii",  5},
    { "abix_owned_text_cp1252",  6},
    {    "abix_owned_text_gbk",  7},
    {   "abix_owned_text_big5",  8},
    {  "abix_owned_text_cp932",  9},
    { "abix_owned_text_euc_jp", 10},
    {  "abix_owned_text_cp949", 11},
};

}   // namespace

bool string_encoding_is_known(uint32_t encoding) { return encoding <= string_encoding_max; }

namespace {

struct StringEncodingName {
    uint32_t encoding;
    const char *name;
    const char *typed_view;
};

constexpr StringEncodingName kStringEncodingNames[] = {
    { 0,    "utf8",    "abix_text_utf8"},
    { 1, "utf16le", "abix_text_utf16le"},
    { 2, "utf16be", "abix_text_utf16be"},
    { 3, "utf32le", "abix_text_utf32le"},
    { 4, "utf32be", "abix_text_utf32be"},
    { 5,   "ascii",   "abix_text_ascii"},
    { 6,  "cp1252",  "abix_text_cp1252"},
    { 7,     "gbk",     "abix_text_gbk"},
    { 8,    "big5",    "abix_text_big5"},
    { 9,   "cp932",   "abix_text_cp932"},
    {10,  "euc_jp",  "abix_text_euc_jp"},
    {11,   "cp949",   "abix_text_cp949"},
    {12,   "bytes",             nullptr},
};

}   // namespace

const char *string_encoding_name(uint32_t encoding) {
    for (const auto &entry : kStringEncodingNames)
        if (entry.encoding == encoding) return entry.name;
    return nullptr;
}

bool string_encoding_from_name(std::string_view name, uint32_t &encoding) {
    for (const auto &entry : kStringEncodingNames) {
        if (name == entry.name) {
            encoding = entry.encoding;
            return true;
        }
    }
    return false;
}

bool abix_text_type_name(uint32_t encoding, std::string &name) {
    for (const auto &entry : kStringEncodingNames) {
        if (entry.encoding == encoding && entry.typed_view != nullptr) {
            name = entry.typed_view;
            return true;
        }
    }
    return false;
}

bool abix_text_encoding(std::string_view name, uint32_t &encoding) {
    for (const auto &entry : kTextEncodingNames) {
        if (name == entry.name) {
            encoding = entry.encoding;
            return true;
        }
    }
    return false;
}

Hash128 type_identity(std::string_view name, uint32_t string_encoding) {
    if (string_encoding == string_encoding_absent) return hash_text(name, 0x54595045);
    std::vector<uint8_t> bytes;
    constexpr char magic[] = "AMC-TYPE";
    bytes.insert(bytes.end(), magic, magic + sizeof(magic) - 1);
    append_u16(bytes, type_identity_encoding_version);
    append_u32(bytes, static_cast<uint32_t>(name.size()));
    bytes.insert(bytes.end(), name.begin(), name.end());
    append_u32(bytes, string_encoding);
    return hash_text(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), 0x54595045);
}

Hash128 assign_type_identity(Type &type) {
    uint32_t encoding = 0;
    if (abix_text_encoding(type.name, encoding)) {
        type.string_encoding = encoding;
        type.string_flags = 0;
    } else {
        type.string_encoding = string_encoding_absent;
        type.string_flags = 0;
    }
    type.id = type_identity(type.name, type.string_encoding);
    return type.id;
}

std::vector<uint8_t> canonical_layout_encoding(
    const ABIModule &module, const Type &type, const std::vector<Field> &fields) {
    std::vector<uint8_t> bytes;
    bytes.reserve(50 + fields.size() * 24);
    std::vector<Hash128> stack{type.id};
    append_layout_encoding(module, type, fields, bytes, stack);
    return bytes;
}

Hash128 canonical_layout_hash(const ABIModule &module, const Type &type, const std::vector<Field> &fields) {
    std::vector<Hash128> stack;
    return layout_hash_with_fields(module, type, fields, stack);
}

void recompute_layout_hashes(ABIModule &module) {
    module.layout_encoding_version = canonical_layout_version;
    for (auto &type : module.types) {
        std::vector<Field> fields;
        fields.reserve(type.field_count);
        for (uint32_t i = 0; i < type.field_count; ++i)
            fields.push_back(module.fields[type.field_begin + i]);
        type.layout_hash = canonical_layout_hash(module, type, fields);
    }
}

Hash128 signature_hash(const Function &function) {
    // Length-prefixed and field-counted so two different (return, parameter)
    // splits can never concatenate to the same byte string.
    std::vector<uint8_t> bytes;
    constexpr char magic[] = "AMC-SIG";
    bytes.insert(bytes.end(), magic, magic + sizeof(magic) - 1);
    append_u16(bytes, signature_encoding_version);
    append_u32(bytes, static_cast<uint32_t>(function.name.size()));
    bytes.insert(bytes.end(), function.name.begin(), function.name.end());
    append_u32(bytes, static_cast<uint32_t>(function.params.size()));
    append_hash(bytes, function.return_type);
    for (const auto &parameter : function.params)
        append_hash(bytes, parameter.type_id);
    return hash_text(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), signature_domain);
}

Hash128 function_identity(const Function &function) {
    // The logical signature is already a hash, so the identity only has to add
    // the call-shape dimensions. Keep the encoding versioned for a future
    // change to the shape fields.
    std::vector<uint8_t> bytes;
    constexpr char magic[] = "AMC-FID";
    bytes.insert(bytes.end(), magic, magic + sizeof(magic) - 1);
    append_u16(bytes, function_identity_encoding_version);
    append_hash(bytes, function.signature);
    append_u32(bytes, function.calling_convention);
    append_u32(bytes, function.flags & (function_variadic | function_has_this));
    return hash_text(
        std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), function_identity_domain);
}

Hash128 error_set_identity(std::string_view name) { return hash_text(name, 0x45525253ULL); }   // "ERRS"

Hash128 method_signature_hash(const InterfaceMethod &method) {
    Function function;
    function.name = method.name;
    function.return_type = method.return_type;
    function.params = method.parameters;
    return signature_hash(function);
}

Hash128 interface_identity(
    const std::string &name, uint32_t version, const std::vector<Hash128> &ordered_method_signatures) {
    std::vector<uint8_t> bytes;
    constexpr char magic[] = "AMC-IFACE";
    bytes.insert(bytes.end(), magic, magic + sizeof(magic) - 1);
    append_u16(bytes, interface_identity_encoding_version);
    append_u32(bytes, static_cast<uint32_t>(name.size()));
    bytes.insert(bytes.end(), name.begin(), name.end());
    append_u32(bytes, version);
    append_u32(bytes, static_cast<uint32_t>(ordered_method_signatures.size()));
    for (const Hash128 &signature : ordered_method_signatures)
        append_hash(bytes, signature);
    return hash_text(
        std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), interface_identity_domain);
}

Hash128 interface_hash(const InterfaceRecord &interface, const std::vector<InterfaceMethod> &methods) {
    std::vector<const InterfaceMethod *> ordered;
    for (uint32_t i = 0; i < interface.method_count; ++i) {
        const InterfaceMethod &method = methods[interface.method_begin + i];
        ordered.push_back(&method);
    }
    std::sort(ordered.begin(), ordered.end(),
        [](const InterfaceMethod *a, const InterfaceMethod *b) { return a->slot < b->slot; });
    std::vector<Hash128> signatures;
    signatures.reserve(ordered.size());
    for (const auto *method : ordered)
        signatures.push_back(method->signature);
    return interface_identity(interface.name, interface.version, signatures);
}

namespace {
void canonical_u32(std::vector<uint8_t> &bytes, uint32_t value) { put_u32(bytes, value); }
void canonical_hash(std::vector<uint8_t> &bytes, Hash128 value) { put_hash(bytes, value); }
void canonical_string(std::vector<uint8_t> &bytes, const std::string &value) {
    canonical_u32(bytes, static_cast<uint32_t>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
}
Hash128 effective_layout_hash(const ABIModule &module, const Type &type) {
    std::vector<Field> fields;
    fields.reserve(type.field_count);
    for (uint32_t i = 0; i < type.field_count; ++i)
        fields.push_back(module.fields[type.field_begin + i]);
    return canonical_layout_hash(module, type, fields);
}
std::vector<Symbol> effective_symbols(const ABIModule &module) {
    if (!module.symbols.empty()) return module.symbols;
    std::vector<Symbol> result;
    for (uint32_t i = 0; i < module.types.size(); ++i)
        result.push_back({module.types[i].name, SymbolKind::TYPE, i});
    for (uint32_t i = 0; i < module.fields.size(); ++i)
        result.push_back({module.fields[i].name, SymbolKind::FIELD, i});
    std::unordered_map<std::string, uint32_t> function_name_counts;
    for (const auto &function : module.functions)
        ++function_name_counts[function.name];
    for (uint32_t i = 0; i < module.functions.size(); ++i) {
        const auto &function = module.functions[i];
        std::string symbol = function.name;
        // A source name is not an ABI entry identity: overloads share it. Keep
        // the human-readable prefix and append a short signature key so tools
        // and generated manifests have a unique symbol per ABI entry.
        if (function_name_counts[function.name] > 1) {
            const Hash128 identity = function_identity(function);
            symbol += fmt::format("#{:08x}{:04x}", identity.lo, static_cast<uint32_t>(identity.hi & 0xffff));
        }
        result.push_back({std::move(symbol), SymbolKind::FUNC, i});
    }
    return result;
}
}   // namespace

std::vector<uint8_t> canonical_bytes(const ABIModule &module) {
    std::vector<uint8_t> bytes;
    canonical_string(bytes, "ABIX-CANONICAL");
    canonical_u32(bytes, 1);
    canonical_u32(bytes, module.arch);
    canonical_u32(bytes, module.os);
    canonical_u32(bytes, module.target_abi);
    canonical_u32(bytes, module.compiler);
    canonical_u32(bytes, module.calling_convention);

    std::vector<uint32_t> type_indices(module.types.size());
    for (uint32_t i = 0; i < type_indices.size(); ++i)
        type_indices[i] = i;
    std::sort(type_indices.begin(), type_indices.end(), [&](uint32_t a, uint32_t b) {
        return module.types[a].id.lo == module.types[b].id.lo ? module.types[a].id.hi < module.types[b].id.hi
                                                              : module.types[a].id.lo < module.types[b].id.lo;
    });
    canonical_u32(bytes, static_cast<uint32_t>(type_indices.size()));
    for (const auto index : type_indices) {
        const auto &type = module.types[index];
        canonical_hash(bytes, type.id);
        canonical_hash(bytes, effective_layout_hash(module, type));
        canonical_u32(bytes, static_cast<uint32_t>(type.kind));
        canonical_u32(bytes, type.flags);
        canonical_u32(bytes, type.size);
        canonical_u32(bytes, type.align);
        canonical_u32(bytes, type.array_count);
        // Only arrays carry an element identity; keep non-array ABI hashes
        // stable by omitting the zero sentinel.
        if (type.element_type.lo != 0 || type.element_type.hi != 0) canonical_hash(bytes, type.element_type);
        canonical_u32(bytes, type.primitive_abi);
        if (type.string_encoding != string_encoding_absent) {
            canonical_u32(bytes, type.string_encoding);
            canonical_u32(bytes, type.string_flags);
        }
        canonical_u32(bytes, type.field_count);
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const auto &field = module.fields[type.field_begin + i];
            canonical_hash(bytes, field.owner_type);
            canonical_hash(bytes, field.type_id);
            canonical_u32(bytes, field.offset);
            canonical_u32(bytes, field.flags);
        }
    }

    std::vector<uint32_t> function_indices(module.functions.size());
    for (uint32_t i = 0; i < function_indices.size(); ++i)
        function_indices[i] = i;
    std::sort(function_indices.begin(), function_indices.end(), [&](uint32_t a, uint32_t b) {
        const auto &x = module.functions[a];
        const auto &y = module.functions[b];
        const Hash128 x_identity = function_identity(x);
        const Hash128 y_identity = function_identity(y);
        if (!(x_identity == y_identity)) {
            return x_identity.lo == y_identity.lo ? x_identity.hi < y_identity.hi : x_identity.lo < y_identity.lo;
        }
        return x.symbol < y.symbol;
    });
    canonical_u32(bytes, static_cast<uint32_t>(function_indices.size()));
    for (const auto index : function_indices) {
        const auto &function = module.functions[index];
        canonical_hash(bytes, function.owner_type);
        canonical_hash(bytes, function.signature);
        canonical_hash(bytes, function.return_type);
        canonical_u32(bytes, function.calling_convention);
        canonical_u32(bytes, function.flags);
        canonical_string(bytes, function.symbol);
        canonical_u32(bytes, static_cast<uint32_t>(function.params.size()));
        for (const auto &parameter : function.params) {
            canonical_hash(bytes, parameter.type_id);
            canonical_u32(bytes, parameter.flags);
        }
    }

    canonical_u32(bytes, static_cast<uint32_t>(module.maps.size()));
    for (const auto &map : module.maps) {
        canonical_hash(bytes, map.source_type);
        canonical_hash(bytes, map.target_type);
        canonical_u32(bytes, map.flags);
        canonical_u32(bytes, static_cast<uint32_t>(map.operations.size()));
        for (const auto &operation : map.operations) {
            bytes.push_back(static_cast<uint8_t>(operation.opcode));
            canonical_u32(bytes, operation.source_field);
            canonical_u32(bytes, operation.target_field);
            canonical_hash(bytes, operation.auxiliary);
        }
    }
    canonical_u32(bytes, static_cast<uint32_t>(module.compatibility.size()));
    for (const auto &record : module.compatibility) {
        canonical_hash(bytes, record.source_type);
        canonical_hash(bytes, record.target_type);
        canonical_u32(bytes, static_cast<uint32_t>(record.kind));
        canonical_u32(bytes, record.map_index);
        canonical_u32(bytes, record.flags);
    }

    auto symbols = effective_symbols(module);
    // Names are diagnostic in ABIHash (§17): sort and encode by identity, not
    // by spelling, so a field/parameter rename cannot perturb the hash.
    std::sort(symbols.begin(), symbols.end(), [](const Symbol &a, const Symbol &b) {
        return static_cast<uint32_t>(a.kind) == static_cast<uint32_t>(b.kind)
                 ? a.target_index < b.target_index
                 : static_cast<uint32_t>(a.kind) < static_cast<uint32_t>(b.kind);
    });
    canonical_u32(bytes, static_cast<uint32_t>(symbols.size()));
    for (const auto &symbol : symbols) {
        canonical_u32(bytes, static_cast<uint32_t>(symbol.kind));
        canonical_u32(bytes, symbol.target_index);
    }
    return bytes;
}

Hash128 abi_hash(const ABIModule &module) {
    const auto bytes = canonical_bytes(module);
    return hash_text(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), 0x41424948415348ULL);
}

std::vector<HashRecord> hash_table(const ABIModule &module) {
    std::vector<HashRecord> records;
    records.push_back({HashKind::ARTIFACT, HashTargetKind::MODULE, 0, 0, abi_hash(module)});
    for (uint32_t i = 0; i < module.types.size(); ++i) {
        records.push_back({HashKind::TYPE_ID, HashTargetKind::TYPE, i, 0, module.types[i].id});
        records.push_back(
            {HashKind::LAYOUT, HashTargetKind::TYPE, i, 0, effective_layout_hash(module, module.types[i])});
    }
    for (uint32_t i = 0; i < module.functions.size(); ++i)
        records.push_back({HashKind::SIGNATURE, HashTargetKind::FUNC, i, 0, module.functions[i].signature});
    return records;
}

namespace {
const Type *find_type_by_name(const ABIModule &, const std::string &);
const Type *find_type_by_id(const ABIModule &, Hash128);
}   // namespace

const char *compatibility_name(CompatibilityKind kind) { return reflect::enum_name(kind, "unknown"); }

namespace {
const Type *find_type_by_name(const ABIModule &module, const std::string &name) {
    const auto it =
        std::find_if(module.types.begin(), module.types.end(), [&](const Type &type) { return type.name == name; });
    return it == module.types.end() ? nullptr : &*it;
}
const Type *find_type_by_id(const ABIModule &module, Hash128 id) {
    const auto it =
        std::find_if(module.types.begin(), module.types.end(), [&](const Type &type) { return type.id == id; });
    return it == module.types.end() ? nullptr : &*it;
}
bool scalar_kind(const Type *type, bool &floating) {
    if (type == nullptr || type->kind != TypeKind::PRIMITIVE) return false;
    const auto abi_kind = static_cast<PrimitiveABIKind>(type->primitive_abi & 0xffu);
    floating = abi_kind == PrimitiveABIKind::AMC_FLOAT;
    return true;
}
}   // namespace

bool build_compatibility(const ABIModule &source, const ABIModule &target, ABIModule &result, std::string &error) {
    if (!validate(source, error) || !validate(target, error)) return false;
    result = target;
    result.compatibility.clear();
    result.maps.clear();

    // build_compatibility pairs every source type with a target type and, for
    // map-compatible records, compares fields by name. Build the lookup tables
    // once instead of scanning both modules for every pair.
    std::unordered_map<std::string, const Type *> target_by_name;
    std::unordered_map<Hash128, const Type *, Hash128Hash> target_by_id;
    std::unordered_map<Hash128, const Type *, Hash128Hash> source_by_id;
    target_by_name.reserve(target.types.size());
    target_by_id.reserve(target.types.size());
    source_by_id.reserve(source.types.size());
    for (const auto &type : target.types) {
        target_by_name.emplace(type.name, &type);
        target_by_id.emplace(type.id, &type);
    }
    for (const auto &type : source.types)
        source_by_id.emplace(type.id, &type);

    const auto lookup = [](const auto &table, Hash128 id) -> const Type * {
        const auto found = table.find(id);
        return found == table.end() ? nullptr : found->second;
    };
    std::unordered_set<Hash128, Hash128Hash> matched_targets;

    for (const auto &from : source.types) {
        // Nominal types are paired by name; primitives fall back to their
        // (ABI-normalised) TypeID so that differently-spelled but ABI-equal
        // scalar types still line up across modules/languages.
        const Type *to = nullptr;
        if (const auto found = target_by_name.find(from.name); found != target_by_name.end()) to = found->second;
        if (to == nullptr) to = lookup(target_by_id, from.id);
        const Hash128 source_layout = effective_layout_hash(source, from);
        // With CLE v2 the layout hash is structural, so an otherwise unmatched
        // type can still pair with a differently named target that has the
        // same physical layout. This is what makes LAYOUT_COMP reachable.
        if (to == nullptr) {
            for (const auto &candidate : target.types) {
                if (matched_targets.count(candidate.id) != 0) continue;
                if (effective_layout_hash(target, candidate) == source_layout) {
                    to = &candidate;
                    break;
                }
            }
        }
        if (to == nullptr || matched_targets.count(to->id) != 0) continue;
        matched_targets.insert(to->id);

        CompatibilityRecord compatibility{from.id, to->id, CompatibilityKind::INCOMP, UINT32_MAX, 0};
        if (from.id == to->id && source_layout == effective_layout_hash(target, *to)) {
            compatibility.kind = CompatibilityKind::IDENTICAL;
        } else if (source_layout == effective_layout_hash(target, *to)) {
            compatibility.kind = CompatibilityKind::LAYOUT_COMP;
        } else if (from.kind == TypeKind::RECORD && to->kind == TypeKind::RECORD) {
            std::unordered_map<std::string, uint32_t> source_fields;
            std::unordered_map<std::string, uint32_t> target_fields;
            source_fields.reserve(from.field_count);
            target_fields.reserve(to->field_count);
            for (uint32_t i = 0; i < from.field_count; ++i)
                source_fields.emplace(source.fields[from.field_begin + i].name, i);
            for (uint32_t i = 0; i < to->field_count; ++i)
                target_fields.emplace(target.fields[to->field_begin + i].name, i);

            MapRecord map{from.id, to->id, from.name, to->name, 0, 0, 0, {}};
            for (uint32_t target_index = 0; target_index < to->field_count; ++target_index) {
                const auto &target_field = target.fields[to->field_begin + target_index];
                const auto source_field = source_fields.find(target_field.name);
                if (source_field == source_fields.end()) {
                    const Type *target_type = lookup(target_by_id, target_field.type_id);
                    map.operations.push_back({MapOpcode::ADD_DEFAULT, UINT32_MAX, target_index, 0, target_field.offset,
                        target_type == nullptr ? 0 : target_type->size, {}});
                    continue;
                }
                const auto &source_field_value = source.fields[from.field_begin + source_field->second];
                if (source_field_value.type_id == target_field.type_id) {
                    const Type *source_type = lookup(source_by_id, source_field_value.type_id);
                    const Type *target_type = lookup(target_by_id, target_field.type_id);
                    const uint32_t source_size = source_type == nullptr ? 0 : source_type->size;
                    const uint32_t target_size = target_type == nullptr ? 0 : target_type->size;
                    map.operations.push_back({MapOpcode::COPY_FIELD, source_field->second, target_index,
                        source_field_value.offset, target_field.offset, std::min(source_size, target_size), {}});
                } else {
                    const Type *source_type = lookup(source_by_id, source_field_value.type_id);
                    const Type *target_type = lookup(target_by_id, target_field.type_id);
                    bool source_float = false, target_float = false;
                    if (!scalar_kind(source_type, source_float)
                        || !scalar_kind(target_type, target_float)
                        || source_float != target_float) {
                        map.operations.clear();
                        break;
                    }
                    map.operations.push_back(
                        {source_float ? MapOpcode::CONVERT_FLOAT : MapOpcode::CONVERT_INT, source_field->second,
                            target_index, source_field_value.offset, target_field.offset, 0, target_field.type_id});
                }
            }
            if (!map.operations.empty()) {
                for (uint32_t source_index = 0; source_index < from.field_count; ++source_index) {
                    const auto &source_field = source.fields[from.field_begin + source_index];
                    if (target_fields.find(source_field.name) == target_fields.end())
                        map.operations.push_back(
                            {MapOpcode::SKIP_FIELD, source_index, UINT32_MAX, source_field.offset, 0, 0, {}});
                }
                map.operation_count = static_cast<uint32_t>(map.operations.size());
                compatibility.kind = CompatibilityKind::MAP_COMP;
                compatibility.map_index = static_cast<uint32_t>(result.maps.size());
                result.maps.push_back(std::move(map));
            }
        }
        result.compatibility.push_back(compatibility);
    }
    return validate(result, error);
}

bool validate(const ABIModule &module, std::string &error) {
    error.clear();
    if (module.validation > 2) {
        error = "unsupported validation mode";
        return false;
    }
    std::unordered_map<std::string, const Type *> type_by_id;
    for (const auto &type : module.types) {
        const bool void_type = is_void_type(type);
        if (type.name.empty()
            || !valid_type_kind(static_cast<uint32_t>(type.kind))
            || (!void_type && (type.size == 0 || type.align == 0 || (type.align & (type.align - 1)) != 0))) {
            error = "invalid type: " + type.name;
            return false;
        }
        if (type.id == Hash128{}) {
            error = "type has no id: " + type.name;
            return false;
        }
        if (!type_by_id.emplace(hash_key(type.id), &type).second) {
            error = "duplicate type id: " + type.name;
            return false;
        }
        if (type.field_begin > module.fields.size() || type.field_count > module.fields.size() - type.field_begin) {
            error = "type field range is out of bounds: " + type.name;
            return false;
        }
        if (type.string_encoding != string_encoding_absent) {
            if (!string_encoding_is_known(type.string_encoding)) {
                error = "unknown string encoding: " + type.name;
                return false;
            }
            if (type.string_flags != 0) {
                error = "unknown string flags: " + type.name;
                return false;
            }
            if (!(type.id == type_identity(type.name, type.string_encoding))) {
                error = "string type id does not include its encoding: " + type.name;
                return false;
            }
            uint32_t name_encoding = 0;
            if (abix_text_encoding(type.name, name_encoding) && name_encoding != type.string_encoding) {
                error = "string type name and encoding disagree: " + type.name;
                return false;
            }
        } else if (type.string_flags != 0) {
            error = "string flags without an encoding: " + type.name;
            return false;
        }
    }
    for (const auto &type : module.types) {
        if (type.kind == TypeKind::ARRAY
            && (type.element_type.lo != 0 || type.element_type.hi != 0)
            && type_by_id.count(hash_key(type.element_type)) == 0) {
            error = "array element references an unknown type: " + type.name;
            return false;
        }
    }
    for (const auto &record : module.call_abi) {
        if (record.target > 1) {
            error = "invalid call-ABI target";
            return false;
        }
        bool found = false;
        for (const auto &function : module.functions) {
            // The record is keyed by the full identity. A logical-signature key
            // belonged to the pre-0.5 artifact layout, which is not readable
            // any more, so it is rejected here instead of guessed.
            if (record.function_identity == function_identity(function)) {
                found = true;
                break;
            }
        }
        if (!found) {
            error = "call-ABI record references an unknown function";
            return false;
        }
    }
    for (const auto &field : module.fields) {
        if (!(field.owner_type == Hash128{}) && type_by_id.count(hash_key(field.owner_type)) == 0) {
            error = "field references unknown owner: " + field.name;
            return false;
        }
        if (field.name.empty()) {
            error = "field has no ABI name";
            return false;
        }
        if (type_by_id.count(hash_key(field.type_id)) == 0) {
            error = "field references unknown type: " + field.name;
            return false;
        }
    }
    for (const auto &type : module.types) {
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const auto &field = module.fields[type.field_begin + i];
            const auto *field_type = type_by_id.at(hash_key(field.type_id));
            if (field.flags & field_bitfield) {
                // Bitfield layout check: the entire bit range must fit inside
                // the parent type.  We use the bit-level position so that a
                // trailing 1-bit field (e.g. libc++ __is_long_) whose
                // underlying integer type would overflow the byte-level check
                // is still accepted.
                const uint32_t bit_offset = field.offset * 8 + ((field.flags >> field_bit_offset_shift) & 0xFF);
                const uint32_t bit_width = (field.flags >> field_bit_width_shift) & 0xFF;
                if (bit_offset + bit_width > type.size * 8) {
                    error = "field exceeds type layout: " + field.name;
                    return false;
                }
            } else {
                // Non-bitfield: the field's storage must fit inside the parent.
                if (field.offset > type.size || field_type->size > type.size - field.offset) {
                    error = "field exceeds type layout: " + field.name;
                    return false;
                }
            }
        }
    }
    std::unordered_set<std::string> function_identities;
    std::unordered_map<std::string, const Function *> function_symbols;
    for (const auto &function : module.functions) {
        if (function.name.empty()) {
            error = "function has no name";
            return false;
        }
        if (!(function.owner_type == Hash128{}) && type_by_id.count(hash_key(function.owner_type)) == 0) {
            error = "function references unknown owner: " + function.name;
            return false;
        }
        if (type_by_id.count(hash_key(function.return_type)) == 0) {
            error = "function references unknown return type: " + function.name;
            return false;
        }
        for (const auto &parameter : function.params) {
            if (type_by_id.count(hash_key(parameter.type_id)) == 0) {
                error = "parameter references unknown type";
                return false;
            }
        }
        if (!(function.signature == signature_hash(function))) {
            error = "function signature is stale: " + function.name;
            return false;
        }
        // The logical signature plus the call shape is the function's identity.
        // Overloads and variadic/non-variadic variants are distinct; only a
        // true duplicate (same owner, signature and call shape) is rejected.
        const Hash128 identity = function_identity(function);
        const std::string identity_key = fmt::format(
            "{:016x}{:016x}:{:016x}{:016x}", function.owner_type.lo, function.owner_type.hi, identity.lo, identity.hi);
        if (!function_identities.insert(identity_key).second) {
            error = "duplicate function identity: "
                  + function.name
                  + " (same owner, signature and call shape; assign distinct extern \"C\" entries or thunks)";
            return false;
        }
        // A projection binds each function to one linker symbol. Overloads and
        // call-shape variants must carry distinct symbols (the C++ frontend
        // records the mangled name); an empty symbol falls back to the source
        // name.
        const std::string symbol = function.symbol.empty() ? function.name : function.symbol;
        if (!function_symbols.emplace(symbol, &function).second) {
            error = "duplicate function symbol: "
                  + symbol
                  + " (two ABI entries would bind the same linker symbol; record the mangled symbol instead)";
            return false;
        }
    }
    for (const auto &symbol : module.symbols) {
        if (!valid_symbol_kind(static_cast<uint32_t>(symbol.kind)) || symbol.name.empty()) {
            error = "invalid symbol: " + symbol.name;
            return false;
        }
        const size_t target_count = symbol.kind == SymbolKind::TYPE  ? module.types.size()
                                  : symbol.kind == SymbolKind::FIELD ? module.fields.size()
                                                                     : module.functions.size();
        if (symbol.target_index >= target_count) {
            error = "invalid symbol target: " + symbol.name;
            return false;
        }
    }
    for (const auto &map : module.maps) {
        const auto *target = find_type_by_id(module, map.target_type);
        if (!target || map.operation_count != map.operations.size()) {
            error = "invalid map record";
            return false;
        }
        for (const auto &operation : map.operations) {
            if (!valid_map_opcode(static_cast<uint8_t>(operation.opcode))
                || (operation.target_field != UINT32_MAX && operation.target_field >= target->field_count)) {
                error = "invalid map operation";
                return false;
            }
        }
    }
    for (const auto &record : module.compatibility) {
        if (!valid_compatibility(static_cast<uint32_t>(record.kind))
            || !find_type_by_id(module, record.target_type)
            || (record.map_index != UINT32_MAX && record.map_index >= module.maps.size())) {
            error = "invalid compatibility record";
            return false;
        }
    }
    // Ownership contract: a mode must be declared (never inferred), must point
    // at a real interaction, and an `owned` return must reference an available
    // release entry point. A contract without a usable release capability is
    // rejected rather than assumed safe.
    uint32_t total_parameters = 0;
    for (const auto &function : module.functions)
        total_parameters += static_cast<uint32_t>(function.params.size());
    for (const auto &contract : module.contracts) {
        if (contract.mode == OwnershipMode::UNSPECIFIED) {
            error = "ownership contract has unspecified mode";
            return false;
        }
        if (contract.target == OwnershipTarget::RETURN) {
            if (contract.target_index >= module.functions.size()) {
                error = "ownership contract references an unknown return value";
                return false;
            }
        } else if (contract.target_index >= total_parameters) {
            error = "ownership contract references an unknown parameter";
            return false;
        }
        const bool has_release = !(contract.release == Hash128{});
        if (has_release) {
            bool found = false;
            for (const auto &function : module.functions)
                if (function.signature == contract.release) {
                    found = true;
                    break;
                }
            if (!found) {
                error = "ownership contract release entry point not found";
                return false;
            }
        } else if (contract.mode == OwnershipMode::OWNED && contract.target == OwnershipTarget::RETURN) {
            error = "owned return value has no release entry point";
            return false;
        }
    }
    std::unordered_map<std::string, const ErrorSet *> error_set_by_id;
    std::vector<bool> error_code_covered(module.error_codes.size(), false);
    for (const auto &set : module.error_sets) {
        if (set.name.empty() || !(set.id == error_set_identity(set.name))) {
            error = "invalid error set identity";
            return false;
        }
        if (!error_set_by_id.emplace(hash_key(set.id), &set).second) {
            error = "duplicate error set";
            return false;
        }
        if (set.code_begin > module.error_codes.size() || set.code_count > module.error_codes.size() - set.code_begin) {
            error = "error set code range is out of range";
            return false;
        }
        std::unordered_map<int32_t, bool> values;
        std::unordered_map<std::string, bool> names;
        for (uint32_t i = 0; i < set.code_count; ++i) {
            const auto &code = module.error_codes[set.code_begin + i];
            if (code.name.empty() || code.value == 0 || !(code.set_id == set.id)) {
                error = "invalid error code record";
                return false;
            }
            if (!values.emplace(code.value, true).second) {
                error = "duplicate error code value";
                return false;
            }
            if (!names.emplace(code.name, true).second) {
                error = "duplicate error code name";
                return false;
            }
            error_code_covered[set.code_begin + i] = true;
        }
    }
    if (std::any_of(error_code_covered.begin(), error_code_covered.end(), [](bool covered) { return !covered; })) {
        error = "error code does not belong to an error set";
        return false;
    }
    for (const auto &contract : module.errors) {
        if (contract.function_index >= module.functions.size()) {
            error = "error contract references an unknown function";
            return false;
        }
        if (contract.domain == 0) {
            error = "error contract has no domain";
            return false;
        }
        if (!(contract.error_set == Hash128{})) {
            const auto found = error_set_by_id.find(hash_key(contract.error_set));
            if (found == error_set_by_id.end()) {
                error = "error contract references an unknown error set";
                return false;
            }
            if (found->second->domain != 0 && found->second->domain != contract.domain) {
                error = "error contract domain does not match its error set";
                return false;
            }
        }
        const auto &function = module.functions[contract.function_index];
        if (contract.status_source == StatusSource::RETURN_FIELD) {
            // The returned record carries the status/value as fields.
            const Type *result = find_type_by_id(module, function.return_type);
            const uint32_t fields = (result != nullptr && result->kind == TypeKind::RECORD) ? result->field_count : 0u;
            if (contract.status_parameter >= fields
                || (contract.value_parameter != UINT32_MAX && contract.value_parameter >= fields)) {
                error = "error contract result field is out of range";
                return false;
            }
        } else if (contract.status_source == StatusSource::PARAMETER
                   && contract.status_parameter >= function.params.size()) {
            error = "error contract status parameter is out of range";
            return false;
        } else if (contract.status_source == StatusSource::RETURN_VALUE
                   && contract.value_parameter != UINT32_MAX
                   && contract.value_parameter >= function.params.size()) {
            error = "error contract value parameter is out of range";
            return false;
        }
    }
    for (const auto &record : module.lowerings) {
        if (!find_type_by_id(module, record.type_id) || !find_type_by_id(module, record.contract_type)) {
            error = "lowering references an unknown type";
            return false;
        }
        if (record.kind > static_cast<uint32_t>(LoweringKind::OWNED_SPAN)
            || record.status > static_cast<uint32_t>(LoweringStatus::UNSUPPORTED)) {
            error = "invalid lowering record";
            return false;
        }
    }
    for (const auto &record : module.pointees) {
        if (!find_type_by_id(module, record.pointer) || !find_type_by_id(module, record.pointee)) {
            error = "pointee reference names an unknown type";
            return false;
        }
    }
    for (const auto &record : module.view_adapters) {
        if (!find_type_by_id(module, record.source_type) || !find_type_by_id(module, record.target_type)) {
            error = "view adapter names an unknown type";
            return false;
        }
        const Hash128 accessors[] = {record.data_accessor, record.size_accessor};
        for (const Hash128 &signature : accessors) {
            bool found = false;
            for (const auto &function : module.functions)
                if (function.signature == signature) {
                    found = true;
                    break;
                }
            if (!found) {
                error = "view adapter names an unknown accessor";
                return false;
            }
        }
    }
    for (const auto &record : module.range_adapters) {
        if (!find_type_by_id(module, record.source_type)) {
            error = "range adapter names an unknown type";
            return false;
        }
        const Hash128 accessors[] = {record.size_accessor, record.at_accessor};
        for (const Hash128 &signature : accessors) {
            bool found = false;
            for (const auto &function : module.functions)
                if (function.signature == signature) {
                    found = true;
                    break;
                }
            if (!found) {
                error = "range adapter names an unknown accessor";
                return false;
            }
        }
    }
    for (const auto &record : module.instantiations) {
        if (!find_type_by_id(module, record.type)) {
            error = "instantiation record names an unknown type";
            return false;
        }
    }
    // Non-intrusive interface contracts. Identity is a content hash, methods are
    // identified by (interface id, slot), and a signature mismatch is rejected
    // rather than tolerated: name or shape alone never implies compatibility.
    std::unordered_map<std::string, const InterfaceRecord *> interface_by_id;
    for (const auto &record : module.interfaces) {
        if (record.name.empty() || record.id == Hash128{}) {
            error = "invalid interface: " + record.name;
            return false;
        }
        if (!interface_by_id.emplace(hash_key(record.id), &record).second) {
            error = "duplicate interface id: " + record.name;
            return false;
        }
        if (record.method_count == 0
            || record.method_begin > module.interface_methods.size()
            || record.method_count > module.interface_methods.size() - record.method_begin) {
            error = "interface method range is out of bounds: " + record.name;
            return false;
        }
        std::unordered_set<uint32_t> slots;
        for (uint32_t i = 0; i < record.method_count; ++i) {
            const auto &method = module.interface_methods[record.method_begin + i];
            if (method.interface_id == Hash128{} || !(method.interface_id == record.id)) {
                error = "interface method has a mismatched interface id";
                return false;
            }
            if (method.name.empty() || method.signature == Hash128{}) {
                error = "interface method has no name or signature";
                return false;
            }
            if (type_by_id.count(hash_key(method.return_type)) == 0) {
                error = "interface method references an unknown return type: " + method.name;
                return false;
            }
            for (const auto &parameter : method.parameters)
                if (type_by_id.count(hash_key(parameter.type_id)) == 0) {
                    error = "interface method parameter references an unknown type";
                    return false;
                }
            if (!(method.signature == method_signature_hash(method))) {
                error = "interface method signature is stale: " + method.name;
                return false;
            }
            if (!slots.insert(method.slot).second) {
                error = "duplicate interface method slot: " + record.name;
                return false;
            }
        }
        if (!(record.id == interface_hash(record, module.interface_methods))) {
            error = "interface identity is stale: " + record.name;
            return false;
        }
    }
    uint32_t claimed_methods = 0;
    for (const auto &record : module.interfaces)
        claimed_methods += record.method_count;
    if (claimed_methods != module.interface_methods.size()) {
        error = "interface method records are not claimed by any interface";
        return false;
    }
    for (const auto &implementation : module.implementations) {
        const auto interface = interface_by_id.find(hash_key(implementation.interface_id));
        if (interface == interface_by_id.end()) {
            error = "implementation references an unknown interface";
            return false;
        }
        if (!find_type_by_id(module, implementation.concrete_type)) {
            error = "implementation references an unknown concrete type";
            return false;
        }
        if (implementation.binding_begin > module.method_bindings.size()
            || implementation.binding_count > module.method_bindings.size() - implementation.binding_begin) {
            error = "implementation binding range is out of bounds";
            return false;
        }
        const InterfaceRecord *contract = interface->second;
        std::unordered_set<uint32_t> bound_slots;
        for (uint32_t i = 0; i < implementation.binding_count; ++i) {
            const auto &binding = module.method_bindings[implementation.binding_begin + i];
            if (!(binding.interface_id == implementation.interface_id)) {
                error = "method binding interface id does not match its implementation";
                return false;
            }
            bool slot_ok = false;
            for (uint32_t m = 0; m < contract->method_count; ++m) {
                const auto &method = module.interface_methods[contract->method_begin + m];
                if (method.slot == binding.slot) {
                    if (!(method.signature == binding.method_signature)) {
                        error = "method binding signature does not match the interface method";
                        return false;
                    }
                    slot_ok = true;
                    break;
                }
            }
            if (!slot_ok) {
                error = "method binding references an unknown interface slot";
                return false;
            }
            if (!(binding.native_function == Hash128{})) {
                bool found = false;
                for (const auto &function : module.functions)
                    if (function.signature == binding.native_function) {
                        found = true;
                        break;
                    }
                if (!found) {
                    error = "method binding references an unknown native function";
                    return false;
                }
            }
            bound_slots.insert(binding.slot);
        }
        if (bound_slots.size() != contract->method_count) {
            error = "implementation does not bind every interface method";
            return false;
        }
    }
    return true;
}

namespace {

std::string normalise_spelling(const std::string &spelling) {
    static const char * const qualifiers[] = {"const", "volatile", "struct", "class", "enum", "union"};
    std::string out;
    std::string token;
    const auto flush = [&]() {
        if (token.empty()) return;
        bool qualifier = false;
        for (const char *q : qualifiers)
            if (token == q) {
                qualifier = true;
                break;
            }
        if (!qualifier) out += token;
        token.clear();
    };
    for (const char c : spelling) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '*' || c == '&') {
            flush();
            continue;
        }
        token += c;
    }
    flush();
    return out;
}

bool spelling_is_const(const std::string &spelling) {
    std::string token;
    for (size_t i = 0; i <= spelling.size(); ++i) {
        const char c = i < spelling.size() ? spelling[i] : ' ';
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (token == "const") return true;
            token.clear();
        } else {
            token += c;
        }
    }
    return false;
}

std::string pointer_pointee_spelling(const std::string &name) {
    if (!name.empty() && name.back() == '*') return name.substr(0, name.size() - 1);
    if (name.rfind("*const", 0) == 0) return name.substr(6);
    if (name.rfind("*mut", 0) == 0) return name.substr(4);
    if (!name.empty() && name[0] == '&') return name.rfind("&mut", 0) == 0 ? name.substr(4) : name.substr(1);
    return name;
}

}   // namespace

Hash128 find_type_id_by_spelling(const ABIModule &module, const std::string &spelling) {
    const std::string wanted = normalise_spelling(spelling);
    for (const auto &type : module.types) {
        // Skip pointers: their normalized spelling strips `*`, so `int*` would
        // otherwise shadow the `int` value type the caller asked for.
        if (type.kind == TypeKind::POINTER) continue;
        if (normalise_spelling(type.name) == wanted) return type.id;
    }
    return Hash128{};
}

LoweringResult evaluate_view(const ABIModule &module, Hash128 type_id, LoweringKind kind, Hash128 element_id,
    const std::string &element_spelling, bool contract_mutable) {
    LoweringResult result;
    result.type_id = type_id;
    result.contract_type = type_id;
    result.kind = static_cast<uint32_t>(kind);
    result.status = static_cast<uint32_t>(LoweringStatus::UNSUPPORTED);
    result.reason = static_cast<uint32_t>(LoweringReason::NOT_A_RECORD);

    const Type *type = find_type_by_id(module, type_id);
    if (!type || type->kind != TypeKind::RECORD) return result;
    if (kind == LoweringKind::STRING_VIEW
        && type->string_encoding != string_encoding_absent
        && !string_encoding_is_known(type->string_encoding)) {
        result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
        return result;
    }

    // sequence-view = { data, length };
    // string-view   = { data, length, encoding } (v0.3.x)
    //              or { data, length, encoding, flags } (v0.5.0).
    // `reserved` is accepted as the v0.4.0 spelling of the same field.
    const uint32_t min_visible = kind == LoweringKind::STRING_VIEW ? 3u : 2u;
    const uint32_t max_visible = kind == LoweringKind::STRING_VIEW ? 4u : 2u;
    uint32_t pointer_size = module.pointer_bits != 0 ? module.pointer_bits / 8 : 0;
    int pointer_index = -1;
    uint32_t visible = 0;
    std::vector<uint32_t> others;
    for (uint32_t i = 0; i < type->field_count; ++i) {
        const auto &field = module.fields[type->field_begin + i];
        if ((field.flags & field_base) != 0 || (field.flags & field_bitfield) != 0) continue;
        ++visible;
        const Type *field_type = find_type_by_id(module, field.type_id);
        if (field_type && field_type->kind == TypeKind::POINTER && pointer_index < 0) {
            pointer_index = static_cast<int>(i);
            if (pointer_size == 0) pointer_size = field_type->size;
        } else {
            others.push_back(i);
        }
    }
    if (visible < min_visible || visible > max_visible) {
        result.reason = static_cast<uint32_t>(LoweringReason::FIELD_COUNT);
        return result;
    }
    if (pointer_index < 0) {
        result.reason = static_cast<uint32_t>(LoweringReason::MISSING_DATA);
        return result;
    }
    // The remaining fields, ordered by offset, are length [, encoding].
    std::sort(others.begin(), others.end(), [&](uint32_t a, uint32_t b) {
        return module.fields[type->field_begin + a].offset < module.fields[type->field_begin + b].offset;
    });
    const uint32_t min_others = kind == LoweringKind::STRING_VIEW ? 2u : 1u;
    const uint32_t max_others = kind == LoweringKind::STRING_VIEW ? 3u : 1u;
    if (others.size() < min_others || others.size() > max_others) {
        result.reason = static_cast<uint32_t>(LoweringReason::FIELD_COUNT);
        return result;
    }
    result.pointer_field = static_cast<uint32_t>(pointer_index);
    result.length_field = others[0];
    const auto &pointer_field = module.fields[type->field_begin + result.pointer_field];
    const auto &length_field = module.fields[type->field_begin + result.length_field];
    const Type *pointer_type = find_type_by_id(module, pointer_field.type_id);
    if (!pointer_type || pointer_size == 0) {
        result.reason = static_cast<uint32_t>(LoweringReason::MISSING_DATA);
        return result;
    }

    // The pointer's recorded pointee (identity + mutability qualifier), if any.
    Hash128 pointee_id{};
    uint32_t pointee_flags = 0;
    bool have_ref = false;
    for (const auto &ref : module.pointees)
        if (ref.pointer == pointer_field.type_id) {
            pointee_id = ref.pointee;
            pointee_flags = ref.flags;
            have_ref = true;
            break;
        }

    // Element type: shape alone is not enough. Match the pointee by TypeID when
    // the pointer records one (the principled path); otherwise fall back to the
    // ABI spelling. `const float *` must not match `SequenceView<i32>`.
    if (!(element_id == Hash128{}) || !element_spelling.empty()) {
        bool match = true;
        if (have_ref && !(element_id == Hash128{})) {
            match = (pointee_id == element_id);
        } else if (!element_spelling.empty()) {
            match = normalise_spelling(pointer_pointee_spelling(pointer_type->name))
                 == normalise_spelling(element_spelling);
        }
        if (!match) {
            result.reason = static_cast<uint32_t>(LoweringReason::ELEMENT_MISMATCH);
            return result;
        }
    }
    // Mutability is a separate qualifier, not part of element identity. Use the
    // recorded qualifier when present; fall back to the spelling otherwise.
    const bool is_const = have_ref ? (pointee_flags & pointee_const) != 0 : spelling_is_const(pointer_type->name);
    if (contract_mutable && is_const) {
        result.reason = static_cast<uint32_t>(LoweringReason::MUTABILITY_MISMATCH);
        return result;
    }
    // Length (and, for a string view, the encoding) must be unsigned integers.
    const Type *length_type = find_type_by_id(module, length_field.type_id);
    if (!length_type
        || (length_type->primitive_abi & 0xffu) != static_cast<uint32_t>(PrimitiveABIKind::AMC_UINT)
        || length_type->size == 0) {
        result.reason = static_cast<uint32_t>(LoweringReason::LENGTH_TYPE);
        return result;
    }
    const amc::Field *encoding_field = nullptr;
    const amc::Type *encoding_type = nullptr;
    if (kind == LoweringKind::STRING_VIEW) {
        encoding_field = &module.fields[type->field_begin + others[1]];
        encoding_type = find_type_by_id(module, encoding_field->type_id);
        if (!encoding_type
            || (encoding_type->primitive_abi & 0xffu) != static_cast<uint32_t>(PrimitiveABIKind::AMC_UINT)
            || encoding_type->size == 0) {
            result.reason = static_cast<uint32_t>(LoweringReason::LENGTH_TYPE);
            return result;
        }
        // v0.5.0 names the trailing word `flags`; v0.4.0 called it `reserved`.
        // It must be the uint32 field immediately after encoding, and an
        // unknown trailing field is not silently treated as padding.
        if (others.size() == 3) {
            const auto &flags_field = module.fields[type->field_begin + others[2]];
            const Type *flags_type = find_type_by_id(module, flags_field.type_id);
            const bool known_name = flags_field.name == "flags" || flags_field.name == "reserved";
            if (!known_name || !flags_type || flags_type->size != 4) {
                result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
                return result;
            }
        }
    }

    // Canonical layout: data at 0, then length, then (string view) encoding,
    // then the optional explicit flags word.
    bool canonical = pointer_field.offset == 0 && length_field.offset == pointer_size;
    if (canonical && kind == LoweringKind::STRING_VIEW) {
        canonical = encoding_field->offset == pointer_size + length_type->size;
        if (canonical && others.size() == 3) {
            const auto &reserved_field = module.fields[type->field_begin + others[2]];
            canonical = reserved_field.offset == encoding_field->offset + encoding_type->size;
        }
    }
    if (canonical) {
        result.status = static_cast<uint32_t>(LoweringStatus::DIRECT);
        result.reason = static_cast<uint32_t>(LoweringReason::OK);
    } else {
        // The exact required fields are present with known layout; a thin
        // representation adapter can reorder them.
        result.status = static_cast<uint32_t>(LoweringStatus::NEEDS_ADAPTER);
        result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
    }
    return result;
}

LoweringResult evaluate_sequence_view(const ABIModule &module, Hash128 type_id, Hash128 element_id,
    const std::string &element_spelling, bool contract_mutable) {
    return evaluate_view(module, type_id, LoweringKind::SEQUENCE_VIEW, element_id, element_spelling, contract_mutable);
}

LoweringResult evaluate_string_view(const ABIModule &module, Hash128 type_id, Hash128 element_id,
    const std::string &element_spelling, bool contract_mutable) {
    return evaluate_view(module, type_id, LoweringKind::STRING_VIEW, element_id, element_spelling, contract_mutable);
}

namespace {

bool byte_discriminant(const Type *type) {
    if (!type || type->kind != TypeKind::PRIMITIVE) return false;
    const uint32_t kind = type->primitive_abi & 0xffu;
    return kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_BOOL)
        || kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_UCHAR)
        || kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_CHAR8)
        || (kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_UINT) && type->size == 1);
}

bool integer_status(const Type *type) {
    if (!type || type->kind != TypeKind::PRIMITIVE) return false;
    const uint32_t kind = type->primitive_abi & 0xffu;
    return (kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_SINT)
               || kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_UINT))
        && type->size >= 4;
}

// Shared matcher for the `optional` and `result` value layouts:
//   optional = { discriminant: bool/u8; payload: T }
//   result   = { status: int;        payload: T }
LoweringResult evaluate_pair(const ABIModule &module, Hash128 type_id, LoweringKind kind, Hash128 element_id,
    const std::string &element_spelling, bool discriminant_is_bool) {
    LoweringResult result;
    result.type_id = type_id;
    result.contract_type = type_id;
    result.kind = static_cast<uint32_t>(kind);
    result.status = static_cast<uint32_t>(LoweringStatus::UNSUPPORTED);
    result.reason = static_cast<uint32_t>(LoweringReason::NOT_A_RECORD);

    const Type *type = find_type_by_id(module, type_id);
    if (!type || type->kind != TypeKind::RECORD) return result;

    int discriminant_index = -1, reserved_index = -1, payload_index = -1;
    int first_visible = -1, last_visible = -1;
    uint32_t visible = 0;
    for (uint32_t i = 0; i < type->field_count; ++i) {
        const auto &field = module.fields[type->field_begin + i];
        if ((field.flags & field_base) != 0 || (field.flags & field_bitfield) != 0) continue;
        ++visible;
        if (field.name == "reserved") {
            reserved_index = static_cast<int>(i);
            continue;
        }
        if (first_visible < 0) first_visible = static_cast<int>(i);
        last_visible = static_cast<int>(i);
    }
    discriminant_index = first_visible;
    payload_index = last_visible;

    // v0.4.0 layouts carry an explicit reserved word:
    //   optional = { discriminant: uint32; reserved: uint32; value: T }
    //   result   = { status: int32;       reserved: uint32; value: T }
    // The v0.3.x two-field layouts are still accepted when reading an older
    // artifact; the caller can decide whether regeneration is required.
    const bool has_reserved = reserved_index >= 0;
    const uint32_t expected_visible = has_reserved ? 3u : 2u;
    if (visible != expected_visible) {
        result.reason = static_cast<uint32_t>(LoweringReason::FIELD_COUNT);
        return result;
    }
    if (discriminant_index < 0 || payload_index < 0) {
        result.reason = static_cast<uint32_t>(LoweringReason::MISSING_DATA);
        return result;
    }
    result.pointer_field = static_cast<uint32_t>(discriminant_index);
    result.length_field = static_cast<uint32_t>(payload_index);
    const auto &discriminant_field = module.fields[type->field_begin + static_cast<uint32_t>(discriminant_index)];
    const auto &payload_field = module.fields[type->field_begin + static_cast<uint32_t>(payload_index)];
    const Type *discriminant_type = find_type_by_id(module, discriminant_field.type_id);
    const Type *payload_type = find_type_by_id(module, payload_field.type_id);

    const bool discriminant_ok = discriminant_is_bool
                                   ? (byte_discriminant(discriminant_type) || integer_status(discriminant_type))
                                   : integer_status(discriminant_type);
    if (!discriminant_ok) {
        result.reason = static_cast<uint32_t>(LoweringReason::MISSING_DATA);
        return result;
    }
    if (has_reserved) {
        const auto &reserved_field = module.fields[type->field_begin + static_cast<uint32_t>(reserved_index)];
        const Type *reserved_type = find_type_by_id(module, reserved_field.type_id);
        if (!reserved_type || reserved_type->size != 4 || reserved_field.offset != 4) {
            result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
            return result;
        }
    }

    // Payload matches the declared element by TypeID (or, failing that, spelling).
    if (!(element_id == Hash128{})) {
        if (!(payload_field.type_id == element_id)) {
            result.reason = static_cast<uint32_t>(LoweringReason::ELEMENT_MISMATCH);
            return result;
        }
    } else if (!element_spelling.empty()) {
        if (!payload_type || normalise_spelling(payload_type->name) != normalise_spelling(element_spelling)) {
            result.reason = static_cast<uint32_t>(LoweringReason::ELEMENT_MISMATCH);
            return result;
        }
    }
    const uint32_t payload_align = payload_type ? (payload_type->align == 0 ? 1 : payload_type->align) : 1;
    const uint32_t expected_offset = has_reserved
                                       ? (8 + payload_align - 1) / payload_align * payload_align
                                       : (discriminant_type->size + payload_align - 1) / payload_align * payload_align;
    if (discriminant_field.offset == 0 && payload_field.offset == expected_offset) {
        result.status = static_cast<uint32_t>(LoweringStatus::DIRECT);
        result.reason = static_cast<uint32_t>(LoweringReason::OK);
    } else {
        result.status = static_cast<uint32_t>(LoweringStatus::NEEDS_ADAPTER);
        result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
    }
    return result;
}

}   // namespace

LoweringResult evaluate_optional(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling) {
    return evaluate_pair(module, type_id, LoweringKind::OPTIONAL, element_id, element_spelling, true);
}

LoweringResult evaluate_result(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling) {
    return evaluate_pair(module, type_id, LoweringKind::RESULT, element_id, element_spelling, false);
}

LoweringResult evaluate_owner(const ABIModule &module, Hash128 type_id) {
    LoweringResult result;
    result.type_id = type_id;
    result.contract_type = type_id;
    result.kind = static_cast<uint32_t>(LoweringKind::OWNER);
    result.status = static_cast<uint32_t>(LoweringStatus::UNSUPPORTED);
    result.reason = static_cast<uint32_t>(LoweringReason::NOT_A_RECORD);

    const Type *type = find_type_by_id(module, type_id);
    if (!type || type->kind != TypeKind::RECORD) return result;

    const auto layout = amc::support::owner_handle_layout(module.pointer_bits / 8);
    const auto field_named = [&](const char *name) -> const Field * {
        for (uint32_t i = 0; i < type->field_count; ++i) {
            const Field &field = module.fields[type->field_begin + i];
            if ((field.flags & field_base) == 0 && (field.flags & field_bitfield) == 0 && field.name == name)
                return &field;
        }
        return nullptr;
    };
    const Field *object = field_named("object");
    const Field *mode = field_named("mode");
    const Field *flags = field_named("flags");
    const Field *destroy = field_named("destroy");
    const Field *module_instance = field_named("module_instance");
    if (type->field_count != 5 || !object || !mode || !flags || !destroy || !module_instance) {
        result.reason = static_cast<uint32_t>(LoweringReason::FIELD_COUNT);
        return result;
    }
    const Type *object_type = find_type_by_id(module, object->type_id);
    const Type *mode_type = find_type_by_id(module, mode->type_id);
    const Type *flags_type = find_type_by_id(module, flags->type_id);
    const Type *destroy_type = find_type_by_id(module, destroy->type_id);
    const Type *module_type = find_type_by_id(module, module_instance->type_id);
    if (!object_type
        || object_type->kind != TypeKind::POINTER
        || !destroy_type
        || destroy_type->kind != TypeKind::POINTER
        || !mode_type
        || mode_type->size != 4
        || !flags_type
        || flags_type->size != 4
        || !module_type
        || module_type->size != 8) {
        result.reason = static_cast<uint32_t>(LoweringReason::MISSING_DATA);
        return result;
    }
    result.pointer_field = static_cast<uint32_t>(object - &module.fields[type->field_begin]);
    if (object->offset == layout.object
        && mode->offset == layout.mode
        && flags->offset == layout.flags
        && destroy->offset == layout.destroy
        && module_instance->offset == layout.module_instance
        && type->size == layout.size
        && type->align == layout.align) {
        result.status = static_cast<uint32_t>(LoweringStatus::DIRECT);
        result.reason = static_cast<uint32_t>(LoweringReason::OK);
    } else {
        result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
    }
    return result;
}

namespace {

const Field *visible_field_named(const ABIModule &module, const Type &type, const char *name) {
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = module.fields[type.field_begin + i];
        if ((field.flags & field_base) == 0 && (field.flags & field_bitfield) == 0 && field.name == name) return &field;
    }
    return nullptr;
}

LoweringResult evaluate_owned_view(const ABIModule &module, Hash128 type_id, LoweringKind kind, Hash128 element_id,
    const std::string &element_spelling, bool string_view) {
    LoweringResult result;
    result.type_id = type_id;
    result.contract_type = type_id;
    result.kind = static_cast<uint32_t>(kind);
    result.status = static_cast<uint32_t>(LoweringStatus::UNSUPPORTED);
    result.reason = static_cast<uint32_t>(LoweringReason::NOT_A_RECORD);

    const Type *type = find_type_by_id(module, type_id);
    if (!type || type->kind != TypeKind::RECORD) return result;
    const Field *view = visible_field_named(module, *type, "view");
    const Field *owner = visible_field_named(module, *type, "owner");
    if (type->field_count != 2 || !view || !owner) {
        result.reason = static_cast<uint32_t>(LoweringReason::FIELD_COUNT);
        return result;
    }
    const Type *view_type = find_type_by_id(module, view->type_id);
    const Type *owner_type = find_type_by_id(module, owner->type_id);
    if (!view_type || !owner_type) {
        result.reason = static_cast<uint32_t>(LoweringReason::MISSING_DATA);
        return result;
    }
    const LoweringResult view_result =
        string_view ? evaluate_string_view(module, view->type_id, element_id, element_spelling, false)
                    : evaluate_sequence_view(module, view->type_id, element_id, element_spelling, false);
    const LoweringResult owner_result = evaluate_owner(module, owner->type_id);
    if (view_result.status != static_cast<uint32_t>(LoweringStatus::DIRECT)
        || owner_result.status != static_cast<uint32_t>(LoweringStatus::DIRECT)) {
        result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
        return result;
    }
    result.pointer_field = view_result.pointer_field;
    result.length_field = view_result.length_field;
    if (view->offset == 0
        && owner->offset == view_type->size
        && type->size == view_type->size + owner_type->size
        && type->align >= owner_type->align) {
        result.status = static_cast<uint32_t>(LoweringStatus::DIRECT);
        result.reason = static_cast<uint32_t>(LoweringReason::OK);
    } else {
        result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
    }
    return result;
}

}   // namespace

LoweringResult evaluate_owned_string(const ABIModule &module, Hash128 type_id) {
    return evaluate_owned_view(module, type_id, LoweringKind::OWNED_STRING, Hash128{}, "", true);
}

LoweringResult evaluate_owned_span(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling) {
    return evaluate_owned_view(module, type_id, LoweringKind::OWNED_SPAN, element_id, element_spelling, false);
}

LoweringResult evaluate_callback(const ABIModule &module, Hash128 type_id) {
    LoweringResult result;
    result.type_id = type_id;
    result.contract_type = type_id;
    result.kind = static_cast<uint32_t>(LoweringKind::CALLBACK);
    result.status = static_cast<uint32_t>(LoweringStatus::UNSUPPORTED);
    result.reason = static_cast<uint32_t>(LoweringReason::NOT_A_RECORD);

    const Type *type = find_type_by_id(module, type_id);
    if (!type || type->kind != TypeKind::RECORD) return result;

    // { function entry, opaque context }: exactly two pointer fields.
    int first = -1, second = -1;
    uint32_t visible = 0;
    for (uint32_t i = 0; i < type->field_count; ++i) {
        const auto &field = module.fields[type->field_begin + i];
        if ((field.flags & field_base) != 0 || (field.flags & field_bitfield) != 0) continue;
        ++visible;
        const Type *field_type = find_type_by_id(module, field.type_id);
        if (!field_type || field_type->kind != TypeKind::POINTER) continue;
        if (first < 0)
            first = static_cast<int>(i);
        else if (second < 0)
            second = static_cast<int>(i);
    }
    if (visible != 2 || first < 0 || second < 0) {
        result.reason =
            static_cast<uint32_t>(visible != 2 ? LoweringReason::FIELD_COUNT : LoweringReason::MISSING_DATA);
        return result;
    }
    result.pointer_field = static_cast<uint32_t>(first);
    result.length_field = static_cast<uint32_t>(second);
    const auto &first_field = module.fields[type->field_begin + static_cast<uint32_t>(first)];
    const auto &second_field = module.fields[type->field_begin + static_cast<uint32_t>(second)];
    if (first_field.offset == 0 && second_field.offset == 8) {
        result.status = static_cast<uint32_t>(LoweringStatus::DIRECT);
        result.reason = static_cast<uint32_t>(LoweringReason::OK);
    } else {
        result.status = static_cast<uint32_t>(LoweringStatus::NEEDS_ADAPTER);
        result.reason = static_cast<uint32_t>(LoweringReason::LAYOUT);
    }
    return result;
}

LoweringResult evaluate_opaque(const ABIModule &module, Hash128 type_id) {
    LoweringResult result;
    result.type_id = type_id;
    result.contract_type = type_id;
    result.kind = static_cast<uint32_t>(LoweringKind::OPAQUE);
    result.status = static_cast<uint32_t>(LoweringStatus::UNSUPPORTED);
    result.reason = static_cast<uint32_t>(LoweringReason::NOT_A_RECORD);

    const Type *type = find_type_by_id(module, type_id);
    if (!type || type->kind != TypeKind::RECORD) return result;
    // An opaque handle is used through accessors; its layout is not consumed.
    result.status = static_cast<uint32_t>(LoweringStatus::DIRECT);
    result.reason = static_cast<uint32_t>(LoweringReason::OK);
    return result;
}

static bool symbol_matches_name(const std::string &name, const std::string &symbol) {
    const auto separator = name.rfind("::");
    return name == symbol || (separator != std::string::npos && name.substr(separator + 2) == symbol);
}

bool resolve_symbols(const ABIModule &module, const std::vector<std::string> &symbols, std::string &error) {
    std::vector<std::string> missing;
    for (const auto &symbol : symbols) {
        bool found = false;
        for (const auto &type : module.types)
            if (symbol_matches_name(type.name, symbol)) {
                found = true;
                break;
            }
        if (!found)
            for (const auto &function : module.functions)
                if (symbol_matches_name(function.name, symbol)) {
                    found = true;
                    break;
                }
        if (!found)
            for (const auto &field : module.fields) {
                if (symbol_matches_name(field.name, symbol)) {
                    found = true;
                    break;
                }
                const Type *owner = find_type_by_id(module, field.owner_type);
                if (owner != nullptr && owner->name + "::" + field.name == symbol) {
                    found = true;
                    break;
                }
            }
        if (!found) missing.push_back(symbol);
    }
    if (missing.empty()) return true;
    error = missing.size() == 1 ? "symbol " : "symbols ";
    for (size_t i = 0; i < missing.size(); ++i) {
        if (i != 0) error += ", ";
        error += "'" + missing[i] + "'";
    }
    error += missing.size() == 1 ? " was not found in the imported files" : " were not found in the imported files";
    return false;
}

bool project_symbols(
    const ABIModule &source, const std::vector<std::string> &symbols, ABIModule &result, std::string &error) {
    if (!validate(source, error)) return false;
    if (!resolve_symbols(source, symbols, error)) return false;
    auto exact_or_short = [](const std::string &name, const std::string &symbol) {
        return symbol_matches_name(name, symbol);
    };
    auto has = [&](const std::string &name) {
        return symbols.empty() || std::any_of(symbols.begin(), symbols.end(), [&](const auto &symbol) {
            return exact_or_short(name, symbol);
        });
    };
    auto member_selector = [&](const std::string &owner, const std::string &member) {
        const std::string qualified = owner + "::" + member;
        return std::any_of(symbols.begin(), symbols.end(),
            [&](const auto &symbol) { return symbol == qualified || symbol == member; });
    };
    std::unordered_set<std::string> selected_type_ids;
    auto add_type = [&](Hash128 id) { selected_type_ids.insert(hash_key(id)); };
    auto has_type = [&](Hash128 id) { return selected_type_ids.count(hash_key(id)) != 0; };
    result = source;
    result.types.clear();
    result.fields.clear();
    result.functions.clear();
    result.symbols.clear();
    result.compatibility.clear();
    result.maps.clear();
    result.owned.clear();
    result.contracts.clear();
    result.errors.clear();
    result.lowerings.clear();
    result.pointees.clear();
    result.view_adapters.clear();
    result.range_adapters.clear();
    result.instantiations.clear();
    result.interfaces.clear();
    result.interface_methods.clear();
    result.implementations.clear();
    result.method_bindings.clear();
    std::unordered_set<std::string> complete_type_ids;
    auto complete = [&](Hash128 id) { complete_type_ids.insert(hash_key(id)); };
    auto is_complete = [&](Hash128 id) { return complete_type_ids.count(hash_key(id)) != 0; };
    for (const auto &type : source.types) {
        if (has(type.name)) {
            add_type(type.id);
            complete(type.id);
        }
        for (uint32_t i = 0; i < type.field_count; ++i)
            if (member_selector(type.name, source.fields[type.field_begin + i].name)) add_type(type.id);
    }
    for (const auto &function : source.functions) {
        const bool owner_complete = !(function.owner_type == Hash128{}) && is_complete(function.owner_type);
        if (!has(function.name) && !owner_complete) continue;
        if (!(function.owner_type == Hash128{}) && !is_complete(function.owner_type)) add_type(function.owner_type);
        result.functions.push_back(function);
        add_type(function.return_type);
        for (const auto &parameter : function.params)
            add_type(parameter.type_id);
    }
    std::unordered_set<std::string> selected_field_keys;
    for (const auto &type : source.types) {
        const bool owner_complete = is_complete(type.id);
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const auto &field = source.fields[type.field_begin + i];
            if (owner_complete || member_selector(type.name, field.name))
                selected_field_keys.insert(hash_key(type.id) + ":" + field.name);
        }
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto &type : source.types) {
            if (!has_type(type.id)) continue;
            for (uint32_t i = 0; i < type.field_count; ++i) {
                const auto field_type = source.fields[type.field_begin + i].type_id;
                if (selected_field_keys.count(hash_key(type.id) + ":" + source.fields[type.field_begin + i].name)
                    && !has_type(field_type)) {
                    add_type(field_type);
                    changed = true;
                }
            }
        }
    }
    for (const auto &type : source.types) {
        if (!has_type(type.id)) continue;
        Type projected = type;
        projected.field_begin = static_cast<uint32_t>(result.fields.size());
        projected.field_count = 0;
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const auto &field = source.fields[type.field_begin + i];
            if (!is_complete(type.id) && selected_field_keys.count(hash_key(type.id) + ":" + field.name) == 0) continue;
            result.fields.push_back(field);
            ++projected.field_count;
        }
        result.types.push_back(std::move(projected));
    }
    // Carry the ownership contract for the types that survived projection.
    for (const auto &record : source.owned)
        if (has_type(record.type_id)) result.owned.push_back(record);
    // Remap ownership contracts to the projected function/parameter indices.
    std::vector<uint32_t> source_param_base(source.functions.size(), 0);
    for (size_t i = 0, running = 0; i < source.functions.size(); ++i) {
        source_param_base[i] = running;
        running += source.functions[i].params.size();
    }
    std::unordered_map<std::string, uint32_t> projected_by_signature;
    std::vector<uint32_t> projected_param_base(result.functions.size(), 0);
    for (size_t i = 0, running = 0; i < result.functions.size(); ++i) {
        projected_by_signature[hash_key(result.functions[i].signature)] = static_cast<uint32_t>(i);
        projected_param_base[i] = running;
        running += result.functions[i].params.size();
    }
    for (const auto &contract : source.contracts) {
        if (contract.target == OwnershipTarget::RETURN) {
            if (contract.target_index >= source.functions.size()) continue;
            const auto found = projected_by_signature.find(hash_key(source.functions[contract.target_index].signature));
            if (found == projected_by_signature.end()) continue;
            OwnershipContract projected = contract;
            projected.target_index = found->second;
            result.contracts.push_back(projected);
        } else {
            size_t owner = 0;
            while (owner < source.functions.size()
                   && contract.target_index >= source_param_base[owner] + source.functions[owner].params.size())
                ++owner;
            if (owner >= source.functions.size()) continue;
            const uint32_t position = contract.target_index - source_param_base[owner];
            const auto found = projected_by_signature.find(hash_key(source.functions[owner].signature));
            if (found == projected_by_signature.end()) continue;
            OwnershipContract projected = contract;
            projected.target_index = projected_param_base[found->second] + position;
            result.contracts.push_back(projected);
        }
    }
    for (const auto &record : source.errors) {
        if (record.function_index >= source.functions.size()) continue;
        const auto found = projected_by_signature.find(hash_key(source.functions[record.function_index].signature));
        if (found == projected_by_signature.end()) continue;
        ErrorContract projected = record;
        projected.function_index = found->second;
        result.errors.push_back(projected);
    }
    for (const auto &record : source.lowerings)
        if (has_type(record.type_id)) result.lowerings.push_back(record);
    for (const auto &record : source.pointees)
        if (has_type(record.pointer) && has_type(record.pointee)) result.pointees.push_back(record);
    for (const auto &record : source.view_adapters)
        if (has_type(record.source_type) && has_type(record.target_type)) result.view_adapters.push_back(record);
    for (const auto &record : source.range_adapters)
        if (has_type(record.source_type)) result.range_adapters.push_back(record);
    for (const auto &record : source.instantiations)
        if (has_type(record.type)) result.instantiations.push_back(record);
    // Interfaces survive projection when every type they mention survives; their
    // methods are re-based. An implementation survives only when its interface,
    // its concrete type and every bound native function survive, so a projected
    // module never carries a dangling binding.
    std::unordered_set<std::string> kept_interfaces;
    for (const auto &record : source.interfaces) {
        bool keep = true;
        for (uint32_t i = 0; i < record.method_count && keep; ++i) {
            const auto &method = source.interface_methods[record.method_begin + i];
            if (!has_type(method.return_type)) keep = false;
            for (const auto &parameter : method.parameters)
                if (!has_type(parameter.type_id)) keep = false;
        }
        if (!keep) continue;
        InterfaceRecord projected = record;
        projected.method_begin = static_cast<uint32_t>(result.interface_methods.size());
        for (uint32_t i = 0; i < record.method_count; ++i)
            result.interface_methods.push_back(source.interface_methods[record.method_begin + i]);
        kept_interfaces.insert(hash_key(projected.id));
        result.interfaces.push_back(projected);
    }
    for (const auto &implementation : source.implementations) {
        if (kept_interfaces.count(hash_key(implementation.interface_id)) == 0) continue;
        if (!has_type(implementation.concrete_type)) continue;
        std::vector<MethodBinding> bindings;
        bool keep = true;
        for (uint32_t i = 0; i < implementation.binding_count; ++i) {
            const auto &binding = source.method_bindings[implementation.binding_begin + i];
            if (!(binding.native_function == Hash128{})) {
                bool found = false;
                for (const auto &function : result.functions)
                    if (function.signature == binding.native_function) {
                        found = true;
                        break;
                    }
                if (!found) {
                    keep = false;
                    break;
                }
            }
            bindings.push_back(binding);
        }
        if (!keep) continue;
        InterfaceImplementation projected = implementation;
        projected.binding_begin = static_cast<uint32_t>(result.method_bindings.size());
        projected.binding_count = static_cast<uint32_t>(bindings.size());
        for (auto &binding : bindings)
            result.method_bindings.push_back(binding);
        result.implementations.push_back(projected);
    }
    if (!symbols.empty() && result.types.empty() && result.functions.empty()) {
        error = "export symbols did not match any ABI declaration";
        return false;
    }
    return validate(result, error);
}

std::string type_kind_name(TypeKind kind) { return reflect::enum_name(kind, "unknown"); }

const SourceOrigin *find_source_origin(const ABIModule &module, Hash128 type_id) {
    for (const auto &source : module.sources)
        if (source.type_id == type_id) return &source;
    return nullptr;
}

bool write_abix(const ABIModule &module, const std::string &path, std::string &error) {
    if (!validate(module, error)) return false;
    std::unordered_map<std::string, uint32_t> string_offsets;
    std::vector<uint8_t> string_bytes;
    auto intern = [&](const std::string &text) {
        const auto existing = string_offsets.find(text);
        if (existing != string_offsets.end()) return existing->second;
        const uint32_t offset = static_cast<uint32_t>(string_bytes.size());
        string_offsets.emplace(text, offset);
        string_bytes.insert(string_bytes.end(), text.begin(), text.end());
        string_bytes.push_back(0);
        return offset;
    };
    intern(module.package_name);
    intern(module.package_version);
    for (const auto &type : module.types)
        intern(type.name);
    for (const auto &field : module.fields)
        intern(field.name);
    for (const auto &map : module.maps) {
        intern(map.source_name);
        intern(map.target_name);
    }
    for (const auto &source : module.sources)
        intern(source.file);
    for (const auto &record : module.interfaces)
        intern(record.name);
    std::vector<Parameter> all_parameters;
    std::vector<uint32_t> parameter_begins;
    for (const auto &function : module.functions) {
        intern(function.name);
        if (!function.symbol.empty()) intern(function.symbol);
        parameter_begins.push_back(static_cast<uint32_t>(all_parameters.size()));
        for (const auto &parameter : function.params) {
            intern(parameter.name);
            all_parameters.push_back(parameter);
        }
    }
    // Interface method parameters share the global parameter table. They are
    // appended after the function parameters, so function parameter indices are
    // unaffected.
    std::vector<uint32_t> method_parameter_begins;
    method_parameter_begins.reserve(module.interface_methods.size());
    for (const auto &method : module.interface_methods) {
        intern(method.name);
        method_parameter_begins.push_back(static_cast<uint32_t>(all_parameters.size()));
        for (const auto &parameter : method.parameters) {
            intern(parameter.name);
            all_parameters.push_back(parameter);
        }
    }
    for (const auto &set : module.error_sets)
        intern(set.name);
    for (const auto &code : module.error_codes)
        intern(code.name);
    std::vector<Symbol> artifact_symbols = effective_symbols(module);
    for (const auto &symbol : artifact_symbols)
        intern(symbol.name);
    std::vector<MapOperation> all_map_operations;
    std::vector<uint32_t> map_operation_begins;
    for (const auto &map : module.maps) {
        map_operation_begins.push_back(static_cast<uint32_t>(all_map_operations.size()));
        all_map_operations.insert(all_map_operations.end(), map.operations.begin(), map.operations.end());
    }

    std::vector<SectionData> sections;
    SectionData string_table{STRINGS, static_cast<uint32_t>(string_offsets.size()), 0, section_required, {}};
    put_u32(string_table.bytes, string_table.count);
    put_u32(string_table.bytes, static_cast<uint32_t>(string_bytes.size()));
    string_table.bytes.insert(string_table.bytes.end(), string_bytes.begin(), string_bytes.end());
    sections.push_back(std::move(string_table));
    SectionData abi_identity{IDENTITY, 1, kIdentityEntrySize, section_required, {}};
    put_u32(abi_identity.bytes, module.arch);
    put_u32(abi_identity.bytes, module.os);
    put_u32(abi_identity.bytes, module.compiler);
    put_u32(abi_identity.bytes, module.calling_convention);
    put_u32(abi_identity.bytes, 0);
    put_hash(abi_identity.bytes, abi_hash(module));
    put_u32(abi_identity.bytes, string_offsets.at(module.package_name));
    put_u32(abi_identity.bytes, static_cast<uint32_t>(module.package_name.size()));
    put_u32(abi_identity.bytes, string_offsets.at(module.package_version));
    put_u32(abi_identity.bytes, static_cast<uint32_t>(module.package_version.size()));
    sections.push_back(std::move(abi_identity));
    SectionData target_table{TARGET, 1, 12, section_required, {}};
    put_u32(target_table.bytes, module.arch);
    put_u32(target_table.bytes, module.os);
    put_u32(target_table.bytes, module.target_abi);
    sections.push_back(std::move(target_table));
    SectionData type_table{TYPES, static_cast<uint32_t>(module.types.size()), kTypeEntrySize, section_required, {}};
    for (const auto &type : module.types) {
        put_hash(type_table.bytes, type.id);
        put_hash(type_table.bytes, effective_layout_hash(module, type));
        put_u32(type_table.bytes, string_offsets.at(type.name));
        put_u32(type_table.bytes, static_cast<uint32_t>(type.name.size()));
        put_u32(type_table.bytes, static_cast<uint32_t>(type.kind));
        put_u32(type_table.bytes, type.flags);
        put_u32(type_table.bytes, type.size);
        put_u32(type_table.bytes, type.align);
        put_u32(type_table.bytes, type.field_begin);
        put_u32(type_table.bytes, type.field_count);
        put_u32(type_table.bytes, type.array_count);
        put_u32(type_table.bytes, type.primitive_abi);
    }
    sections.push_back(std::move(type_table));
    // Element identities are an optional section; an artifact without it simply
    // carries no array element identity.
    SectionData type_element_table{TYPE_ELEMENTS, 0, kTypeElementEntrySize, 0, {}};
    for (uint32_t i = 0; i < module.types.size(); ++i) {
        const auto &type = module.types[i];
        if (type.element_type.lo == 0 && type.element_type.hi == 0) continue;
        put_u32(type_element_table.bytes, i);
        put_hash(type_element_table.bytes, type.element_type);
        ++type_element_table.count;
    }
    if (type_element_table.count != 0) sections.push_back(std::move(type_element_table));
    // Type-level string encodings are an optional section, like TYPE_ELEMENTS.
    // A reader that predates it simply sees no type-level encoding (dynamic
    // views) and must not infer one from the type name.
    SectionData type_string_table{TYPE_STRINGS, 0, kTypeStringEntrySize, 0, {}};
    for (uint32_t i = 0; i < module.types.size(); ++i) {
        const auto &type = module.types[i];
        if (type.string_encoding == string_encoding_absent) continue;
        put_u32(type_string_table.bytes, i);
        put_u32(type_string_table.bytes, type.string_encoding);
        put_u32(type_string_table.bytes, type.string_flags);
        ++type_string_table.count;
    }
    if (type_string_table.count != 0) sections.push_back(std::move(type_string_table));
    SectionData call_abi_table{CALL_ABI, static_cast<uint32_t>(module.call_abi.size()), kCallAbiEntrySize, 0, {}};
    for (const auto &record : module.call_abi) {
        put_hash(call_abi_table.bytes, record.function_identity);
        put_u32(call_abi_table.bytes, record.target);
        put_u32(call_abi_table.bytes, record.reserved);
        put_hash(call_abi_table.bytes, record.call_abi);
    }
    if (call_abi_table.count != 0) sections.push_back(std::move(call_abi_table));
    SectionData field_table{FIELDS, static_cast<uint32_t>(module.fields.size()), kFieldEntrySize, section_required, {}};
    for (const auto &field : module.fields) {
        put_hash(field_table.bytes, field.owner_type);
        put_u32(field_table.bytes, string_offsets.at(field.name));
        put_u32(field_table.bytes, static_cast<uint32_t>(field.name.size()));
        put_hash(field_table.bytes, field.type_id);
        put_u32(field_table.bytes, field.offset);
        put_u32(field_table.bytes, field.flags);
    }
    sections.push_back(std::move(field_table));
    SectionData function_table{
        FUNCTIONS, static_cast<uint32_t>(module.functions.size()), kFunctionEntrySize, section_required, {}};
    for (uint32_t i = 0; i < module.functions.size(); ++i) {
        const auto &function = module.functions[i];
        put_hash(function_table.bytes, function.owner_type);
        put_u32(function_table.bytes, string_offsets.at(function.name));
        put_u32(function_table.bytes, static_cast<uint32_t>(function.name.size()));
        put_hash(function_table.bytes, function.signature);
        put_hash(function_table.bytes, function.return_type);
        put_u32(function_table.bytes, parameter_begins[i]);
        put_u32(function_table.bytes, static_cast<uint32_t>(function.params.size()));
        put_u32(function_table.bytes, function.calling_convention);
        put_u32(function_table.bytes, function.flags);
    }
    sections.push_back(std::move(function_table));
    // Optional link-symbol table. When it is absent (or a record is empty) the
    // consumer falls back to `Function::name`; a C++ projection records the
    // mangled symbol so overloads and call-shape variants bind to distinct
    // entries.
    SectionData function_symbol_table{
        FUNCTION_SYMBOLS, static_cast<uint32_t>(module.functions.size()), kFunctionSymbolEntrySize, 0, {}};
    bool has_function_symbol = false;
    for (const auto &function : module.functions) {
        put_u32(function_symbol_table.bytes, function.symbol.empty() ? 0 : string_offsets.at(function.symbol));
        put_u32(function_symbol_table.bytes, static_cast<uint32_t>(function.symbol.size()));
        if (!function.symbol.empty()) has_function_symbol = true;
    }
    if (has_function_symbol) sections.push_back(std::move(function_symbol_table));
    SectionData parameter_table{
        PARAMETERS, static_cast<uint32_t>(all_parameters.size()), kParameterEntrySize, section_required, {}};
    for (const auto &parameter : all_parameters) {
        put_u32(parameter_table.bytes, string_offsets.at(parameter.name));
        put_u32(parameter_table.bytes, static_cast<uint32_t>(parameter.name.size()));
        put_hash(parameter_table.bytes, parameter.type_id);
        put_u32(parameter_table.bytes, parameter.flags);
    }
    sections.push_back(std::move(parameter_table));
    SectionData symbol_table{
        SYMBOLS, static_cast<uint32_t>(artifact_symbols.size()), kSymbolEntrySize, section_required, {}};
    for (const auto &symbol : artifact_symbols) {
        put_u32(symbol_table.bytes, string_offsets.at(symbol.name));
        put_u32(symbol_table.bytes, static_cast<uint32_t>(symbol.name.size()));
        put_u32(symbol_table.bytes, static_cast<uint32_t>(symbol.kind));
        put_u32(symbol_table.bytes, symbol.target_index);
    }
    sections.push_back(std::move(symbol_table));
    SectionData descriptor{HASH_DESCRIPTOR, 1, kHashDescriptorEntrySize, section_required, {}};
    put_u16(descriptor.bytes, kHashAlgorithm);
    put_u16(descriptor.bytes, 1);
    put_u32(descriptor.bytes, 1);
    put_u32(descriptor.bytes, 0);
    put_u32(descriptor.bytes, 0);
    sections.push_back(std::move(descriptor));
    const auto records = hash_table(module);
    SectionData hash_table_section{
        HASH_RECORDS, static_cast<uint32_t>(records.size()), kHashRecordEntrySize, section_required, {}};
    for (const auto &record : records) {
        put_u32(hash_table_section.bytes, static_cast<uint32_t>(record.kind));
        put_u32(hash_table_section.bytes, static_cast<uint32_t>(record.target_kind));
        put_u32(hash_table_section.bytes, record.target_index);
        put_u32(hash_table_section.bytes, record.flags);
        put_hash(hash_table_section.bytes, record.value);
    }
    sections.push_back(std::move(hash_table_section));
    SectionData compatibility_table{
        COMPATIBILITY, static_cast<uint32_t>(module.compatibility.size()), kCompatibilityEntrySize, 0, {}};
    for (const auto &record : module.compatibility) {
        put_hash(compatibility_table.bytes, record.source_type);
        put_hash(compatibility_table.bytes, record.target_type);
        put_u32(compatibility_table.bytes, static_cast<uint32_t>(record.kind));
        put_u32(compatibility_table.bytes, record.map_index);
        put_u32(compatibility_table.bytes, record.flags);
    }
    sections.push_back(std::move(compatibility_table));
    SectionData map_table{MAPS, static_cast<uint32_t>(module.maps.size()), kMapEntrySize, 0, {}};
    for (uint32_t i = 0; i < module.maps.size(); ++i) {
        const auto &map = module.maps[i];
        put_hash(map_table.bytes, map.source_type);
        put_hash(map_table.bytes, map.target_type);
        put_u32(map_table.bytes, string_offsets.at(map.source_name));
        put_u32(map_table.bytes, static_cast<uint32_t>(map.source_name.size()));
        put_u32(map_table.bytes, string_offsets.at(map.target_name));
        put_u32(map_table.bytes, static_cast<uint32_t>(map.target_name.size()));
        put_u32(map_table.bytes, map_operation_begins[i]);
        put_u32(map_table.bytes, static_cast<uint32_t>(map.operations.size()));
        put_u32(map_table.bytes, map.flags);
    }
    sections.push_back(std::move(map_table));
    SectionData operation_table{
        MAP_OPERATIONS, static_cast<uint32_t>(all_map_operations.size()), kMapOperationEntrySize, 0, {}};
    for (const auto &operation : all_map_operations) {
        operation_table.bytes.push_back(static_cast<uint8_t>(operation.opcode));
        operation_table.bytes.push_back(0);
        put_u16(operation_table.bytes, 0);
        put_u32(operation_table.bytes, operation.source_field);
        put_u32(operation_table.bytes, operation.target_field);
        put_u32(operation_table.bytes, operation.source_offset);
        put_u32(operation_table.bytes, operation.target_offset);
        put_u32(operation_table.bytes, operation.byte_count);
        put_hash(operation_table.bytes, operation.auxiliary);
    }
    sections.push_back(std::move(operation_table));

    // Optional, debug-only source origins. Excluded from the artifact hash.
    if (!module.sources.empty()) {
        SectionData source_table{SOURCES, static_cast<uint32_t>(module.sources.size()), kSourceEntrySize, 0, {}};
        for (const auto &source : module.sources) {
            put_hash(source_table.bytes, source.type_id);
            put_u32(source_table.bytes, string_offsets.at(source.file));
            put_u32(source_table.bytes, static_cast<uint32_t>(source.file.size()));
            put_u32(source_table.bytes, source.line);
            put_u32(source_table.bytes, source.column);
        }
        sections.push_back(std::move(source_table));
    }

    // Optional ownership contract. Excluded from ABI identity (it is a
    // contract, not a layout fact); old readers ignore the unknown section.
    if (!module.owned.empty()) {
        SectionData owned_table{OWNED, static_cast<uint32_t>(module.owned.size()), kOwnedEntrySize, 0, {}};
        for (const auto &record : module.owned) {
            put_hash(owned_table.bytes, record.type_id);
            put_hash(owned_table.bytes, record.create);
            put_hash(owned_table.bytes, record.destroy);
            put_u32(owned_table.bytes, record.flags);
        }
        sections.push_back(std::move(owned_table));
    }

    // Optional per-interaction ownership contract. Like `owned`, it is excluded
    // from ABI identity and unknown to old readers.
    if (!module.contracts.empty()) {
        SectionData contract_table{
            CONTRACTS, static_cast<uint32_t>(module.contracts.size()), kContractEntrySize, 0, {}};
        for (const auto &record : module.contracts) {
            put_u32(contract_table.bytes, static_cast<uint32_t>(record.target));
            put_u32(contract_table.bytes, record.target_index);
            put_u32(contract_table.bytes, static_cast<uint32_t>(record.mode));
            put_u32(contract_table.bytes, record.flags);
            put_hash(contract_table.bytes, record.release);
        }
        sections.push_back(std::move(contract_table));
    }

    // Optional error-boundary contract. Like `owned`/`contracts`, excluded from
    // ABI identity and unknown to old readers.
    if (!module.errors.empty()) {
        SectionData error_table{ERRORS, static_cast<uint32_t>(module.errors.size()), kErrorEntrySize, 0, {}};
        for (const auto &record : module.errors) {
            put_u32(error_table.bytes, record.function_index);
            put_u32(error_table.bytes, static_cast<uint32_t>(record.status_source));
            put_u32(error_table.bytes, record.status_parameter);
            put_u64(error_table.bytes, static_cast<uint64_t>(record.success_value));
            put_u32(error_table.bytes, record.value_parameter);
            put_u32(error_table.bytes, record.flags);
            put_u64(error_table.bytes, record.domain);
            put_u32(error_table.bytes, static_cast<uint32_t>(record.condition));
            put_hash(error_table.bytes, record.error_set);
        }
        sections.push_back(std::move(error_table));
    }

    // Optional error-set tables: named code tables referenced by an error
    // boundary. Like the error table, they are contract metadata and never feed
    // ABI identity.
    if (!module.error_sets.empty()) {
        SectionData set_table{ERROR_SETS, static_cast<uint32_t>(module.error_sets.size()), kErrorSetEntrySize, 0, {}};
        for (const auto &record : module.error_sets) {
            put_hash(set_table.bytes, record.id);
            put_u32(set_table.bytes, string_offsets.at(record.name));
            put_u32(set_table.bytes, static_cast<uint32_t>(record.name.size()));
            put_u64(set_table.bytes, record.domain);
            put_u32(set_table.bytes, static_cast<uint32_t>(record.condition));
            put_u32(set_table.bytes, record.flags);
            put_u32(set_table.bytes, record.code_begin);
            put_u32(set_table.bytes, record.code_count);
        }
        sections.push_back(std::move(set_table));
    }
    if (!module.error_codes.empty()) {
        SectionData code_table{
            ERROR_CODES, static_cast<uint32_t>(module.error_codes.size()), kErrorCodeEntrySize, 0, {}};
        for (const auto &record : module.error_codes) {
            put_hash(code_table.bytes, record.set_id);
            put_u32(code_table.bytes, string_offsets.at(record.name));
            put_u32(code_table.bytes, static_cast<uint32_t>(record.name.size()));
            put_u32(code_table.bytes, static_cast<uint32_t>(record.value));
            put_u32(code_table.bytes, static_cast<uint32_t>(record.condition));
            put_u32(code_table.bytes, record.flags);
        }
        sections.push_back(std::move(code_table));
    }

    // Optional target platform facts (pointer width / endianness). Excluded
    // from ABI identity; unknown to old readers.
    if (module.pointer_bits != 0 || module.endianness != 0) {
        SectionData platform_table{PLATFORM, 1, kPlatformEntrySize, 0, {}};
        put_u32(platform_table.bytes, module.pointer_bits);
        put_u32(platform_table.bytes, module.endianness);
        sections.push_back(std::move(platform_table));
    }

    // Optional ABIX-STD lowering results. Excluded from ABI identity.
    if (!module.lowerings.empty()) {
        SectionData lowering_table{LOWERING, static_cast<uint32_t>(module.lowerings.size()), kLoweringEntrySize, 0, {}};
        for (const auto &record : module.lowerings) {
            put_hash(lowering_table.bytes, record.type_id);
            put_hash(lowering_table.bytes, record.contract_type);
            put_u32(lowering_table.bytes, record.kind);
            put_u32(lowering_table.bytes, record.status);
            put_u32(lowering_table.bytes, record.reason);
            put_u32(lowering_table.bytes, record.pointer_field);
            put_u32(lowering_table.bytes, record.length_field);
        }
        sections.push_back(std::move(lowering_table));
    }

    // Optional pointer -> pointee references. Excluded from ABI identity.
    if (!module.pointees.empty()) {
        SectionData pointee_table{POINTEES, static_cast<uint32_t>(module.pointees.size()), kPointeeEntrySize, 0, {}};
        for (const auto &record : module.pointees) {
            put_hash(pointee_table.bytes, record.pointer);
            put_hash(pointee_table.bytes, record.pointee);
            put_u32(pointee_table.bytes, record.flags);
        }
        sections.push_back(std::move(pointee_table));
    }

    // Optional container -> sequence-view adapters (accessor based).
    if (!module.view_adapters.empty()) {
        SectionData adapter_table{
            VIEW_ADAPTERS, static_cast<uint32_t>(module.view_adapters.size()), kViewAdapterEntrySize, 0, {}};
        for (const auto &record : module.view_adapters) {
            put_hash(adapter_table.bytes, record.source_type);
            put_hash(adapter_table.bytes, record.target_type);
            put_hash(adapter_table.bytes, record.data_accessor);
            put_hash(adapter_table.bytes, record.size_accessor);
        }
        sections.push_back(std::move(adapter_table));
    }

    // Optional container -> iterable range adapters (accessor based).
    if (!module.range_adapters.empty()) {
        SectionData range_table{
            RANGE_ADAPTERS, static_cast<uint32_t>(module.range_adapters.size()), kRangeAdapterEntrySize, 0, {}};
        for (const auto &record : module.range_adapters) {
            put_hash(range_table.bytes, record.source_type);
            put_hash(range_table.bytes, record.size_accessor);
            put_hash(range_table.bytes, record.at_accessor);
        }
        sections.push_back(std::move(range_table));
    }

    // Optional instantiation request identities.
    if (!module.instantiations.empty()) {
        SectionData instantiation_table{
            INSTANTIATIONS, static_cast<uint32_t>(module.instantiations.size()), kInstantiationEntrySize, 0, {}};
        for (const auto &record : module.instantiations) {
            put_hash(instantiation_table.bytes, record.request);
            put_hash(instantiation_table.bytes, record.type);
        }
        sections.push_back(std::move(instantiation_table));
    }

    // Optional non-intrusive interface contract: identity, methods and
    // implementation bindings. Excluded from ABI identity; unknown to old
    // readers, which skip the optional sections.
    if (!module.interfaces.empty()) {
        SectionData interface_table{
            INTERFACES, static_cast<uint32_t>(module.interfaces.size()), kInterfaceEntrySize, 0, {}};
        for (const auto &record : module.interfaces) {
            put_hash(interface_table.bytes, record.id);
            put_u32(interface_table.bytes, string_offsets.at(record.name));
            put_u32(interface_table.bytes, static_cast<uint32_t>(record.name.size()));
            put_u32(interface_table.bytes, record.version);
            put_u32(interface_table.bytes, record.method_begin);
            put_u32(interface_table.bytes, record.method_count);
            put_u32(interface_table.bytes, record.flags);
        }
        sections.push_back(std::move(interface_table));
    }
    if (!module.interface_methods.empty()) {
        SectionData method_table{INTERFACE_METHODS, static_cast<uint32_t>(module.interface_methods.size()),
            kInterfaceMethodEntrySize, 0, {}};
        for (uint32_t i = 0; i < module.interface_methods.size(); ++i) {
            const auto &method = module.interface_methods[i];
            put_hash(method_table.bytes, method.interface_id);
            put_u32(method_table.bytes, string_offsets.at(method.name));
            put_u32(method_table.bytes, static_cast<uint32_t>(method.name.size()));
            put_hash(method_table.bytes, method.signature);
            put_hash(method_table.bytes, method.return_type);
            put_u32(method_table.bytes, method_parameter_begins[i]);
            put_u32(method_table.bytes, static_cast<uint32_t>(method.parameters.size()));
            put_u32(method_table.bytes, method.slot);
            put_u32(method_table.bytes, method.flags);
        }
        sections.push_back(std::move(method_table));
    }
    if (!module.implementations.empty()) {
        SectionData implementation_table{
            IMPLEMENTATIONS, static_cast<uint32_t>(module.implementations.size()), kImplementationEntrySize, 0, {}};
        for (const auto &record : module.implementations) {
            put_hash(implementation_table.bytes, record.interface_id);
            put_hash(implementation_table.bytes, record.concrete_type);
            put_u32(implementation_table.bytes, record.binding_begin);
            put_u32(implementation_table.bytes, record.binding_count);
            put_u32(implementation_table.bytes, record.flags);
        }
        sections.push_back(std::move(implementation_table));
    }
    if (!module.method_bindings.empty()) {
        SectionData binding_table{
            METHOD_BINDINGS, static_cast<uint32_t>(module.method_bindings.size()), kMethodBindingEntrySize, 0, {}};
        for (const auto &record : module.method_bindings) {
            put_hash(binding_table.bytes, record.interface_id);
            put_hash(binding_table.bytes, record.method_signature);
            put_hash(binding_table.bytes, record.native_function);
            put_u32(binding_table.bytes, record.slot);
            put_u32(binding_table.bytes, record.flags);
        }
        sections.push_back(std::move(binding_table));
    }
    SectionData layout_encoding_section{LAYOUT_ENCODING, 1, 4, 0, {}};
    put_u32(layout_encoding_section.bytes, canonical_layout_version);
    sections.push_back(std::move(layout_encoding_section));
    SectionData validation_section{VALIDATION, 1, 4, 0, {}};
    put_u32(validation_section.bytes, module.validation);
    sections.push_back(std::move(validation_section));

    std::vector<uint8_t> bytes = {'A', 'B', 'I', 'X'};
    put_u32(bytes, kFormatVersion);
    put_u16(bytes, kHashAlgorithm);
    put_u16(bytes, kHeaderReserved);
    put_u32(bytes, 0);
    put_u32(bytes, static_cast<uint32_t>(sections.size()));
    put_u32(bytes, kHeaderSize);
    const size_t directory_offset = bytes.size();
    bytes.resize(directory_offset + sections.size() * kDirectoryEntrySize);
    for (size_t i = 0; i < sections.size(); ++i) {
        const auto &section = sections[i];
        const uint32_t section_offset = static_cast<uint32_t>(bytes.size());
        const size_t entry_offset = directory_offset + i * kDirectoryEntrySize;
        const uint32_t values[] = {section.id, section_offset, static_cast<uint32_t>(section.bytes.size()),
            section.count, section.entry_size, section.flags};
        for (size_t field = 0; field < 6; ++field)
            for (int byte = 0; byte < 4; ++byte)
                bytes[entry_offset + field * 4 + byte] = static_cast<uint8_t>(values[field] >> (byte * 8));
        bytes.insert(bytes.end(), section.bytes.begin(), section.bytes.end());
    }
    // The artifact is a binary image; write_binary_file keeps it out of the
    // Windows CRT text mode and reports llvm::sys::fs errors explicitly.
    if (auto err = support::write_binary_file(path, bytes)) {
        error = "cannot write output: " + path + ": " + support::error_message(std::move(err));
        return false;
    }
    return true;
}

bool read_abix(const std::string &path, ABIModule &module, std::string &error) {
    error.clear();
    auto bytes_or = support::read_binary_file(path);
    if (!bytes_or) {
        error = "cannot open input: " + path + ": " + bytes_or.getError().message();
        return false;
    }
    std::vector<uint8_t> bytes = std::move(*bytes_or);
    if (bytes.size() < kHeaderSize || memcmp(bytes.data(), "ABIX", 4) != 0) {
        error = "invalid ABIX header";
        return false;
    }
    size_t header_offset = 4;
    uint32_t version = 0;
    uint16_t hash_algorithm = 0, reserved = 0;
    uint32_t flags = 0, section_count = 0, directory_offset = 0;
    if (!read_u32(bytes, header_offset, version, error)
        || !read_u16(bytes, header_offset, hash_algorithm, error)
        || !read_u16(bytes, header_offset, reserved, error)
        || !read_u32(bytes, header_offset, flags, error)
        || !read_u32(bytes, header_offset, section_count, error)
        || !read_u32(bytes, header_offset, directory_offset, error))
        return false;
    if (version != kFormatVersion || hash_algorithm != kHashAlgorithm) {
        error = fmt::format(
            "unsupported ABIX format or hash algorithm "
            "(file version {:#x}, hash {}, supported version {:#x}, hash {})",
            version, hash_algorithm, kFormatVersion, kHashAlgorithm);
        return false;
    }
    if (section_count == 0
        || section_count > 64
        || !in_bounds(directory_offset, section_count * kDirectoryEntrySize, bytes.size())) {
        error = "invalid section directory";
        return false;
    }
    std::unordered_map<uint32_t, DirectoryEntry> directory;
    for (uint32_t i = 0; i < section_count; ++i) {
        size_t entry_offset = directory_offset + i * kDirectoryEntrySize;
        uint32_t id = 0;
        DirectoryEntry entry{};
        if (!read_u32(bytes, entry_offset, id, error)
            || !read_u32(bytes, entry_offset, entry.offset, error)
            || !read_u32(bytes, entry_offset, entry.byte_length, error)
            || !read_u32(bytes, entry_offset, entry.count, error)
            || !read_u32(bytes, entry_offset, entry.entry_size, error)
            || !read_u32(bytes, entry_offset, entry.flags, error))
            return false;
        if (id == 0
            || directory.count(id) != 0
            || !in_bounds(entry.offset, entry.byte_length, bytes.size())
            || !table_size_matches(entry.byte_length, entry.count, entry.entry_size)) {
            error = "invalid section directory entry";
            return false;
        }
        if (id > Section::TARGET && (entry.flags & section_required) != 0) {
            error = "unsupported required section";
            return false;
        }
        directory.emplace(id, entry);
    }
    auto required = [&](Section id, uint32_t entry_size) -> const DirectoryEntry * {
        const auto it = directory.find(id);
        if (it == directory.end()
            || it->second.entry_size != entry_size
            || (it->second.flags & section_required) == 0) {
            error = "missing or invalid required section";
            return nullptr;
        }
        return &it->second;
    };
    auto optional = [&](Section id, uint32_t entry_size) -> const DirectoryEntry * {
        const auto it = directory.find(id);
        if (it == directory.end()) return nullptr;
        if (it->second.entry_size != entry_size) {
            error = "invalid optional section";
            return nullptr;
        }
        return &it->second;
    };
    const auto *string_table = required(Section::STRINGS, 0);
    const auto *abi_identity = required(Section::IDENTITY, kIdentityEntrySize);
    const auto *target_table = required(Section::TARGET, 12);
    const auto *type_table = required(Section::TYPES, kTypeEntrySize);
    const auto *type_element_table = optional(Section::TYPE_ELEMENTS, kTypeElementEntrySize);
    const auto *type_string_table = optional(Section::TYPE_STRINGS, kTypeStringEntrySize);
    const auto *call_abi_table = optional(Section::CALL_ABI, kCallAbiEntrySize);
    const auto *field_table = required(Section::FIELDS, kFieldEntrySize);
    const auto *function_table = required(Section::FUNCTIONS, kFunctionEntrySize);
    const auto *function_symbol_table = optional(Section::FUNCTION_SYMBOLS, kFunctionSymbolEntrySize);
    const auto *parameter_table = required(Section::PARAMETERS, kParameterEntrySize);
    const auto *symbol_table = required(Section::SYMBOLS, kSymbolEntrySize);
    const auto *descriptor_table = required(Section::HASH_DESCRIPTOR, kHashDescriptorEntrySize);
    const auto *hash_table_section = required(Section::HASH_RECORDS, kHashRecordEntrySize);
    const auto *compatibility_table = optional(Section::COMPATIBILITY, kCompatibilityEntrySize);
    const auto *map_table = optional(Section::MAPS, kMapEntrySize);
    const auto *operation_table = optional(Section::MAP_OPERATIONS, kMapOperationEntrySize);
    const auto *source_table = optional(Section::SOURCES, kSourceEntrySize);
    const auto *owned_table = optional(Section::OWNED, kOwnedEntrySize);
    const auto *contract_table = optional(Section::CONTRACTS, kContractEntrySize);
    const auto *error_table = optional(Section::ERRORS, kErrorEntrySize);
    const auto *error_set_table = optional(Section::ERROR_SETS, kErrorSetEntrySize);
    const auto *error_code_table = optional(Section::ERROR_CODES, kErrorCodeEntrySize);
    const auto *platform_table = optional(Section::PLATFORM, kPlatformEntrySize);
    const auto *lowering_table = optional(Section::LOWERING, kLoweringEntrySize);
    const auto *pointee_table = optional(Section::POINTEES, kPointeeEntrySize);
    const auto *view_adapter_table = optional(Section::VIEW_ADAPTERS, kViewAdapterEntrySize);
    const auto *range_adapter_table = optional(Section::RANGE_ADAPTERS, kRangeAdapterEntrySize);
    const auto *instantiation_table = optional(Section::INSTANTIATIONS, kInstantiationEntrySize);
    const auto *interface_table = optional(Section::INTERFACES, kInterfaceEntrySize);
    const auto *interface_method_table = optional(Section::INTERFACE_METHODS, kInterfaceMethodEntrySize);
    const auto *implementation_table = optional(Section::IMPLEMENTATIONS, kImplementationEntrySize);
    const auto *method_binding_table = optional(Section::METHOD_BINDINGS, kMethodBindingEntrySize);
    const auto *layout_encoding_table = optional(Section::LAYOUT_ENCODING, 4);
    const auto *validation_table = optional(Section::VALIDATION, 4);
    if (!error.empty()) return false;
    if (!string_table
        || !abi_identity
        || !type_table
        || !field_table
        || !function_table
        || !parameter_table
        || !symbol_table
        || !descriptor_table
        || !hash_table_section
        || !target_table
        || ((map_table == nullptr) != (operation_table == nullptr)))
        return false;
    if (abi_identity->count != 1 || target_table->count != 1 || string_table->byte_length < 8) {
        error = "invalid ABI identity, target, or string table";
        return false;
    }
    size_t string_header_offset = string_table->offset;
    uint32_t string_count = 0, string_byte_count = 0;
    if (!read_u32(bytes, string_header_offset, string_count, error)
        || !read_u32(bytes, string_header_offset, string_byte_count, error)
        || string_count != string_table->count
        || string_byte_count != string_table->byte_length - 8
        || !in_bounds(static_cast<uint32_t>(string_header_offset), string_byte_count, bytes.size())) {
        error = "invalid string table";
        return false;
    }
    const uint32_t string_base = static_cast<uint32_t>(string_header_offset);
    auto read_string = [&](uint32_t offset, uint32_t length, std::string &result) {
        if (offset > string_byte_count
            || length > string_byte_count - offset
            || !in_bounds(string_base + offset, length, bytes.size())) {
            error = "string reference out of bounds";
            return false;
        }
        result.assign(reinterpret_cast<const char *>(bytes.data() + string_base + offset), length);
        return true;
    };
    module = {};
    size_t target_offset = target_table->offset;
    if (!read_u32(bytes, target_offset, module.arch, error)
        || !read_u32(bytes, target_offset, module.os, error)
        || !read_u32(bytes, target_offset, module.target_abi, error))
        return false;
    size_t identity_offset = abi_identity->offset;
    uint32_t identity_flags = 0, package_name_offset = 0, package_name_length = 0, package_version_offset = 0,
             package_version_length = 0;
    uint32_t identity_arch = 0, identity_os = 0;
    Hash128 artifact_hash{};
    if (!read_u32(bytes, identity_offset, identity_arch, error)
        || !read_u32(bytes, identity_offset, identity_os, error)
        || !read_u32(bytes, identity_offset, module.compiler, error)
        || !read_u32(bytes, identity_offset, module.calling_convention, error)
        || !read_u32(bytes, identity_offset, identity_flags, error)
        || !read_hash(bytes, identity_offset, artifact_hash, error)
        || !read_u32(bytes, identity_offset, package_name_offset, error)
        || !read_u32(bytes, identity_offset, package_name_length, error)
        || !read_u32(bytes, identity_offset, package_version_offset, error)
        || !read_u32(bytes, identity_offset, package_version_length, error)
        || !read_string(package_name_offset, package_name_length, module.package_name)
        || !read_string(package_version_offset, package_version_length, module.package_version)
        || identity_arch != module.arch
        || identity_os != module.os)
        return false;
    size_t type_offset = type_table->offset;
    for (uint32_t i = 0; i < type_table->count; ++i) {
        Type type;
        uint32_t name_offset = 0, name_length = 0, kind = 0;
        if (!read_hash(bytes, type_offset, type.id, error)
            || !read_hash(bytes, type_offset, type.layout_hash, error)
            || !read_u32(bytes, type_offset, name_offset, error)
            || !read_u32(bytes, type_offset, name_length, error)
            || !read_u32(bytes, type_offset, kind, error)
            || !read_u32(bytes, type_offset, type.flags, error)
            || !read_u32(bytes, type_offset, type.size, error)
            || !read_u32(bytes, type_offset, type.align, error)
            || !read_u32(bytes, type_offset, type.field_begin, error)
            || !read_u32(bytes, type_offset, type.field_count, error)
            || !read_u32(bytes, type_offset, type.array_count, error)
            || !read_u32(bytes, type_offset, type.primitive_abi, error)
            || !valid_type_kind(kind)
            || !read_string(name_offset, name_length, type.name)) {
            if (error.empty()) error = "invalid type kind";
            return false;
        }
        type.kind = static_cast<TypeKind>(kind);
        module.types.push_back(std::move(type));
    }
    if (type_element_table != nullptr) {
        size_t element_offset = type_element_table->offset;
        for (uint32_t i = 0; i < type_element_table->count; ++i) {
            uint32_t type_index = 0;
            Hash128 element{};
            if (!read_u32(bytes, element_offset, type_index, error)
                || !read_hash(bytes, element_offset, element, error)
                || type_index >= module.types.size()) {
                if (error.empty()) error = "type element reference is out of bounds";
                return false;
            }
            module.types[type_index].element_type = element;
        }
    }
    if (type_string_table != nullptr) {
        size_t string_offset = type_string_table->offset;
        for (uint32_t i = 0; i < type_string_table->count; ++i) {
            uint32_t type_index = 0, encoding = 0, flags = 0;
            if (!read_u32(bytes, string_offset, type_index, error)
                || !read_u32(bytes, string_offset, encoding, error)
                || !read_u32(bytes, string_offset, flags, error)
                || type_index >= module.types.size()) {
                if (error.empty()) error = "type string reference is out of bounds";
                return false;
            }
            if (!string_encoding_is_known(encoding)) {
                error = "unknown string encoding in TYPE_STRINGS";
                return false;
            }
            if (flags != 0) {
                error = "unknown string flags in TYPE_STRINGS";
                return false;
            }
            module.types[type_index].string_encoding = encoding;
            module.types[type_index].string_flags = flags;
        }
    }
    if (call_abi_table != nullptr) {
        size_t call_abi_offset = call_abi_table->offset;
        for (uint32_t i = 0; i < call_abi_table->count; ++i) {
            CallAbiRecord record;
            if (!read_hash(bytes, call_abi_offset, record.function_identity, error)
                || !read_u32(bytes, call_abi_offset, record.target, error)
                || !read_u32(bytes, call_abi_offset, record.reserved, error)
                || !read_hash(bytes, call_abi_offset, record.call_abi, error))
                return false;
            module.call_abi.push_back(record);
        }
    }
    size_t field_offset = field_table->offset;
    for (uint32_t i = 0; i < field_table->count; ++i) {
        Field field;
        uint32_t name_offset = 0, name_length = 0;
        if (!read_hash(bytes, field_offset, field.owner_type, error)
            || !read_u32(bytes, field_offset, name_offset, error)
            || !read_u32(bytes, field_offset, name_length, error)
            || !read_hash(bytes, field_offset, field.type_id, error)
            || !read_u32(bytes, field_offset, field.offset, error)
            || !read_u32(bytes, field_offset, field.flags, error)
            || !read_string(name_offset, name_length, field.name))
            return false;
        module.fields.push_back(std::move(field));
    }
    std::vector<Parameter> all_parameters;
    size_t parameter_offset = parameter_table->offset;
    for (uint32_t i = 0; i < parameter_table->count; ++i) {
        Parameter parameter;
        uint32_t name_offset = 0, name_length = 0;
        if (!read_u32(bytes, parameter_offset, name_offset, error)
            || !read_u32(bytes, parameter_offset, name_length, error)
            || !read_hash(bytes, parameter_offset, parameter.type_id, error)
            || !read_u32(bytes, parameter_offset, parameter.flags, error)
            || !read_string(name_offset, name_length, parameter.name))
            return false;
        all_parameters.push_back(std::move(parameter));
    }
    size_t function_offset = function_table->offset;
    for (uint32_t i = 0; i < function_table->count; ++i) {
        Function function;
        uint32_t name_offset = 0, name_length = 0, parameter_begin = 0, parameter_count = 0;
        if (!read_hash(bytes, function_offset, function.owner_type, error)
            || !read_u32(bytes, function_offset, name_offset, error)
            || !read_u32(bytes, function_offset, name_length, error)
            || !read_hash(bytes, function_offset, function.signature, error)
            || !read_hash(bytes, function_offset, function.return_type, error)
            || !read_u32(bytes, function_offset, parameter_begin, error)
            || !read_u32(bytes, function_offset, parameter_count, error)
            || !read_u32(bytes, function_offset, function.calling_convention, error)
            || !read_u32(bytes, function_offset, function.flags, error)
            || parameter_begin > all_parameters.size()
            || parameter_count > all_parameters.size() - parameter_begin
            || !read_string(name_offset, name_length, function.name)) {
            if (error.empty()) error = "function parameter range out of bounds";
            return false;
        }
        function.params.insert(function.params.end(), all_parameters.begin() + parameter_begin,
            all_parameters.begin() + parameter_begin + parameter_count);
        module.functions.push_back(std::move(function));
    }
    if (function_symbol_table != nullptr) {
        if (function_symbol_table->count != module.functions.size()) {
            error = "function symbol table does not match the function table";
            return false;
        }
        size_t function_symbol_offset = function_symbol_table->offset;
        for (auto &function : module.functions) {
            uint32_t symbol_offset = 0, symbol_length = 0;
            if (!read_u32(bytes, function_symbol_offset, symbol_offset, error)
                || !read_u32(bytes, function_symbol_offset, symbol_length, error))
                return false;
            if (symbol_length != 0 && !read_string(symbol_offset, symbol_length, function.symbol)) return false;
        }
    }
    // Optional sections are independent of the format version: a missing
    // `FunctionSymbols` section leaves every `symbol` empty, and consumers fall
    // back to `Function::name`. There is no signature-keyed call-ABI record to
    // migrate; pre-0.5 artifacts are rejected by the header check.
    size_t symbol_offset = symbol_table->offset;
    for (uint32_t i = 0; i < symbol_table->count; ++i) {
        Symbol symbol;
        uint32_t name_offset = 0, name_length = 0, kind = 0;
        if (!read_u32(bytes, symbol_offset, name_offset, error)
            || !read_u32(bytes, symbol_offset, name_length, error)
            || !read_u32(bytes, symbol_offset, kind, error)
            || !read_u32(bytes, symbol_offset, symbol.target_index, error)
            || !valid_symbol_kind(kind)
            || !read_string(name_offset, name_length, symbol.name)) {
            if (error.empty()) error = "invalid symbol kind";
            return false;
        }
        symbol.kind = static_cast<SymbolKind>(kind);
        module.symbols.push_back(std::move(symbol));
    }
    std::vector<MapOperation> all_operations;
    size_t operation_offset = operation_table ? operation_table->offset : 0;
    for (uint32_t i = 0; operation_table && i < operation_table->count; ++i) {
        if (operation_offset >= bytes.size()) {
            error = "truncated map operation";
            return false;
        }
        const uint8_t opcode = bytes[operation_offset++];
        ++operation_offset;
        uint16_t reserved = 0;
        MapOperation operation;
        if (!read_u16(bytes, operation_offset, reserved, error)
            || !read_u32(bytes, operation_offset, operation.source_field, error)
            || !read_u32(bytes, operation_offset, operation.target_field, error)
            || !read_u32(bytes, operation_offset, operation.source_offset, error)
            || !read_u32(bytes, operation_offset, operation.target_offset, error)
            || !read_u32(bytes, operation_offset, operation.byte_count, error)
            || !read_hash(bytes, operation_offset, operation.auxiliary, error)
            || !valid_map_opcode(opcode)) {
            error = "invalid map operation";
            return false;
        }
        operation.opcode = static_cast<MapOpcode>(opcode);
        all_operations.push_back(operation);
    }
    size_t map_offset = map_table ? map_table->offset : 0;
    for (uint32_t i = 0; map_table && i < map_table->count; ++i) {
        MapRecord map;
        uint32_t begin = 0, source_name_offset = 0, source_name_length = 0, target_name_offset = 0,
                 target_name_length = 0;
        if (!read_hash(bytes, map_offset, map.source_type, error)
            || !read_hash(bytes, map_offset, map.target_type, error)
            || !read_u32(bytes, map_offset, source_name_offset, error)
            || !read_u32(bytes, map_offset, source_name_length, error)
            || !read_u32(bytes, map_offset, target_name_offset, error)
            || !read_u32(bytes, map_offset, target_name_length, error)
            || !read_u32(bytes, map_offset, begin, error)
            || !read_u32(bytes, map_offset, map.operation_count, error)
            || !read_u32(bytes, map_offset, map.flags, error)
            || begin > all_operations.size()
            || map.operation_count > all_operations.size() - begin
            || !read_string(source_name_offset, source_name_length, map.source_name)
            || !read_string(target_name_offset, target_name_length, map.target_name)) {
            error = "invalid map record";
            return false;
        }
        map.operation_begin = begin;
        map.operations.insert(
            map.operations.end(), all_operations.begin() + begin, all_operations.begin() + begin + map.operation_count);
        module.maps.push_back(std::move(map));
    }
    size_t compatibility_offset = compatibility_table ? compatibility_table->offset : 0;
    for (uint32_t i = 0; compatibility_table && i < compatibility_table->count; ++i) {
        CompatibilityRecord record;
        uint32_t kind = 0;
        if (!read_hash(bytes, compatibility_offset, record.source_type, error)
            || !read_hash(bytes, compatibility_offset, record.target_type, error)
            || !read_u32(bytes, compatibility_offset, kind, error)
            || !read_u32(bytes, compatibility_offset, record.map_index, error)
            || !read_u32(bytes, compatibility_offset, record.flags, error)
            || !valid_compatibility(kind)) {
            error = "invalid compatibility record";
            return false;
        }
        record.kind = static_cast<CompatibilityKind>(kind);
        module.compatibility.push_back(record);
    }
    size_t source_offset = source_table ? source_table->offset : 0;
    for (uint32_t i = 0; source_table && i < source_table->count; ++i) {
        SourceOrigin origin;
        uint32_t file_offset = 0, file_length = 0;
        if (!read_hash(bytes, source_offset, origin.type_id, error)
            || !read_u32(bytes, source_offset, file_offset, error)
            || !read_u32(bytes, source_offset, file_length, error)
            || !read_u32(bytes, source_offset, origin.line, error)
            || !read_u32(bytes, source_offset, origin.column, error)
            || !read_string(file_offset, file_length, origin.file)) {
            error = "invalid source origin record";
            return false;
        }
        module.sources.push_back(std::move(origin));
    }
    size_t owned_offset = owned_table ? owned_table->offset : 0;
    for (uint32_t i = 0; owned_table && i < owned_table->count; ++i) {
        OwnedType record;
        if (!read_hash(bytes, owned_offset, record.type_id, error)
            || !read_hash(bytes, owned_offset, record.create, error)
            || !read_hash(bytes, owned_offset, record.destroy, error)
            || !read_u32(bytes, owned_offset, record.flags, error)) {
            error = "invalid ownership record";
            return false;
        }
        module.owned.push_back(record);
    }
    size_t contract_offset = contract_table ? contract_table->offset : 0;
    for (uint32_t i = 0; contract_table && i < contract_table->count; ++i) {
        OwnershipContract record;
        uint32_t target = 0, mode = 0;
        if (!read_u32(bytes, contract_offset, target, error)
            || !read_u32(bytes, contract_offset, record.target_index, error)
            || !read_u32(bytes, contract_offset, mode, error)
            || !read_u32(bytes, contract_offset, record.flags, error)
            || !read_hash(bytes, contract_offset, record.release, error)
            || target > static_cast<uint32_t>(OwnershipTarget::RETURN)
            || mode > static_cast<uint32_t>(OwnershipMode::COPY)) {
            error = "invalid ownership contract record";
            return false;
        }
        record.target = static_cast<OwnershipTarget>(target);
        record.mode = static_cast<OwnershipMode>(mode);
        module.contracts.push_back(record);
    }
    size_t error_offset = error_table ? error_table->offset : 0;
    for (uint32_t i = 0; error_table && i < error_table->count; ++i) {
        ErrorContract record;
        uint32_t status = 0;
        uint32_t condition = 0;
        uint64_t success = 0;
        if (!read_u32(bytes, error_offset, record.function_index, error)
            || !read_u32(bytes, error_offset, status, error)
            || !read_u32(bytes, error_offset, record.status_parameter, error)
            || !read_u64(bytes, error_offset, success, error)
            || !read_u32(bytes, error_offset, record.value_parameter, error)
            || !read_u32(bytes, error_offset, record.flags, error)
            || !read_u64(bytes, error_offset, record.domain, error)
            || !read_u32(bytes, error_offset, condition, error)
            || !read_hash(bytes, error_offset, record.error_set, error)
            || record.domain == 0
            || status > static_cast<uint32_t>(StatusSource::RETURN_FIELD)) {
            error = "invalid error contract record";
            return false;
        }
        record.status_source = static_cast<StatusSource>(status);
        record.success_value = static_cast<int64_t>(success);
        record.condition = static_cast<int32_t>(condition);
        module.errors.push_back(record);
    }
    size_t error_set_offset = error_set_table ? error_set_table->offset : 0;
    for (uint32_t i = 0; error_set_table && i < error_set_table->count; ++i) {
        ErrorSet record;
        uint32_t name_offset = 0, name_length = 0, condition = 0;
        if (!read_hash(bytes, error_set_offset, record.id, error)
            || !read_u32(bytes, error_set_offset, name_offset, error)
            || !read_u32(bytes, error_set_offset, name_length, error)
            || !read_u64(bytes, error_set_offset, record.domain, error)
            || !read_u32(bytes, error_set_offset, condition, error)
            || !read_u32(bytes, error_set_offset, record.flags, error)
            || !read_u32(bytes, error_set_offset, record.code_begin, error)
            || !read_u32(bytes, error_set_offset, record.code_count, error)
            || !read_string(name_offset, name_length, record.name)) {
            error = "invalid error set record";
            return false;
        }
        record.condition = static_cast<int32_t>(condition);
        module.error_sets.push_back(record);
    }
    size_t error_code_offset = error_code_table ? error_code_table->offset : 0;
    for (uint32_t i = 0; error_code_table && i < error_code_table->count; ++i) {
        ErrorCode record;
        uint32_t name_offset = 0, name_length = 0, value = 0, condition = 0;
        if (!read_hash(bytes, error_code_offset, record.set_id, error)
            || !read_u32(bytes, error_code_offset, name_offset, error)
            || !read_u32(bytes, error_code_offset, name_length, error)
            || !read_u32(bytes, error_code_offset, value, error)
            || !read_u32(bytes, error_code_offset, condition, error)
            || !read_u32(bytes, error_code_offset, record.flags, error)
            || !read_string(name_offset, name_length, record.name)) {
            error = "invalid error code record";
            return false;
        }
        record.value = static_cast<int32_t>(value);
        record.condition = static_cast<int32_t>(condition);
        module.error_codes.push_back(record);
    }
    if (platform_table) {
        size_t platform_offset = platform_table->offset;
        if (!read_u32(bytes, platform_offset, module.pointer_bits, error)
            || !read_u32(bytes, platform_offset, module.endianness, error))
            return false;
    }
    size_t lowering_offset = lowering_table ? lowering_table->offset : 0;
    for (uint32_t i = 0; lowering_table && i < lowering_table->count; ++i) {
        LoweringResult record;
        if (!read_hash(bytes, lowering_offset, record.type_id, error)
            || !read_hash(bytes, lowering_offset, record.contract_type, error)
            || !read_u32(bytes, lowering_offset, record.kind, error)
            || !read_u32(bytes, lowering_offset, record.status, error)
            || !read_u32(bytes, lowering_offset, record.reason, error)
            || !read_u32(bytes, lowering_offset, record.pointer_field, error)
            || !read_u32(bytes, lowering_offset, record.length_field, error)
            || record.kind > static_cast<uint32_t>(LoweringKind::OWNED_SPAN)
            || record.status > static_cast<uint32_t>(LoweringStatus::UNSUPPORTED)
            || record.reason > static_cast<uint32_t>(LoweringReason::LAYOUT)) {
            error = "invalid lowering record";
            return false;
        }
        module.lowerings.push_back(record);
    }
    size_t pointee_offset = pointee_table ? pointee_table->offset : 0;
    for (uint32_t i = 0; pointee_table && i < pointee_table->count; ++i) {
        PointeeRef record;
        if (!read_hash(bytes, pointee_offset, record.pointer, error)
            || !read_hash(bytes, pointee_offset, record.pointee, error)
            || !read_u32(bytes, pointee_offset, record.flags, error)) {
            error = "invalid pointee record";
            return false;
        }
        module.pointees.push_back(record);
    }
    size_t adapter_offset = view_adapter_table ? view_adapter_table->offset : 0;
    for (uint32_t i = 0; view_adapter_table && i < view_adapter_table->count; ++i) {
        ViewAdapter record;
        if (!read_hash(bytes, adapter_offset, record.source_type, error)
            || !read_hash(bytes, adapter_offset, record.target_type, error)
            || !read_hash(bytes, adapter_offset, record.data_accessor, error)
            || !read_hash(bytes, adapter_offset, record.size_accessor, error)) {
            error = "invalid view adapter record";
            return false;
        }
        module.view_adapters.push_back(record);
    }
    size_t range_offset = range_adapter_table ? range_adapter_table->offset : 0;
    for (uint32_t i = 0; range_adapter_table && i < range_adapter_table->count; ++i) {
        RangeAdapter record;
        if (!read_hash(bytes, range_offset, record.source_type, error)
            || !read_hash(bytes, range_offset, record.size_accessor, error)
            || !read_hash(bytes, range_offset, record.at_accessor, error)) {
            error = "invalid range adapter record";
            return false;
        }
        module.range_adapters.push_back(record);
    }
    size_t instantiation_offset = instantiation_table ? instantiation_table->offset : 0;
    for (uint32_t i = 0; instantiation_table && i < instantiation_table->count; ++i) {
        InstantiationRecord record;
        if (!read_hash(bytes, instantiation_offset, record.request, error)
            || !read_hash(bytes, instantiation_offset, record.type, error)) {
            error = "invalid instantiation record";
            return false;
        }
        module.instantiations.push_back(record);
    }
    size_t interface_offset = interface_table ? interface_table->offset : 0;
    for (uint32_t i = 0; interface_table && i < interface_table->count; ++i) {
        InterfaceRecord record;
        uint32_t name_offset = 0, name_length = 0;
        if (!read_hash(bytes, interface_offset, record.id, error)
            || !read_u32(bytes, interface_offset, name_offset, error)
            || !read_u32(bytes, interface_offset, name_length, error)
            || !read_u32(bytes, interface_offset, record.version, error)
            || !read_u32(bytes, interface_offset, record.method_begin, error)
            || !read_u32(bytes, interface_offset, record.method_count, error)
            || !read_u32(bytes, interface_offset, record.flags, error)
            || !read_string(name_offset, name_length, record.name)) {
            error = "invalid interface record";
            return false;
        }
        module.interfaces.push_back(std::move(record));
    }
    size_t interface_method_offset = interface_method_table ? interface_method_table->offset : 0;
    for (uint32_t i = 0; interface_method_table && i < interface_method_table->count; ++i) {
        InterfaceMethod method;
        uint32_t name_offset = 0, name_length = 0, parameter_begin = 0, parameter_count = 0;
        if (!read_hash(bytes, interface_method_offset, method.interface_id, error)
            || !read_u32(bytes, interface_method_offset, name_offset, error)
            || !read_u32(bytes, interface_method_offset, name_length, error)
            || !read_hash(bytes, interface_method_offset, method.signature, error)
            || !read_hash(bytes, interface_method_offset, method.return_type, error)
            || !read_u32(bytes, interface_method_offset, parameter_begin, error)
            || !read_u32(bytes, interface_method_offset, parameter_count, error)
            || !read_u32(bytes, interface_method_offset, method.slot, error)
            || !read_u32(bytes, interface_method_offset, method.flags, error)
            || parameter_begin > all_parameters.size()
            || parameter_count > all_parameters.size() - parameter_begin
            || !read_string(name_offset, name_length, method.name)) {
            error = "invalid interface method record";
            return false;
        }
        method.parameters.insert(method.parameters.end(), all_parameters.begin() + parameter_begin,
            all_parameters.begin() + parameter_begin + parameter_count);
        module.interface_methods.push_back(std::move(method));
    }
    size_t implementation_offset = implementation_table ? implementation_table->offset : 0;
    for (uint32_t i = 0; implementation_table && i < implementation_table->count; ++i) {
        InterfaceImplementation record;
        if (!read_hash(bytes, implementation_offset, record.interface_id, error)
            || !read_hash(bytes, implementation_offset, record.concrete_type, error)
            || !read_u32(bytes, implementation_offset, record.binding_begin, error)
            || !read_u32(bytes, implementation_offset, record.binding_count, error)
            || !read_u32(bytes, implementation_offset, record.flags, error)) {
            error = "invalid interface implementation record";
            return false;
        }
        module.implementations.push_back(record);
    }
    size_t binding_offset = method_binding_table ? method_binding_table->offset : 0;
    for (uint32_t i = 0; method_binding_table && i < method_binding_table->count; ++i) {
        MethodBinding record;
        if (!read_hash(bytes, binding_offset, record.interface_id, error)
            || !read_hash(bytes, binding_offset, record.method_signature, error)
            || !read_hash(bytes, binding_offset, record.native_function, error)
            || !read_u32(bytes, binding_offset, record.slot, error)
            || !read_u32(bytes, binding_offset, record.flags, error)) {
            error = "invalid method binding record";
            return false;
        }
        module.method_bindings.push_back(record);
    }
    size_t descriptor_offset = descriptor_table->offset;
    uint16_t descriptor_algorithm = 0, descriptor_version = 0;
    uint32_t canonical_version = 0, descriptor_flags = 0, descriptor_reserved = 0;
    if (!read_u16(bytes, descriptor_offset, descriptor_algorithm, error)
        || !read_u16(bytes, descriptor_offset, descriptor_version, error)
        || !read_u32(bytes, descriptor_offset, canonical_version, error)
        || !read_u32(bytes, descriptor_offset, descriptor_flags, error)
        || !read_u32(bytes, descriptor_offset, descriptor_reserved, error)
        || descriptor_algorithm != kHashAlgorithm
        || descriptor_version != 1
        || canonical_version != 1) {
        error = "unsupported hash descriptor";
        return false;
    }
    std::vector<HashRecord> loaded_records;
    size_t hash_offset = hash_table_section->offset;
    for (uint32_t i = 0; i < hash_table_section->count; ++i) {
        HashRecord record;
        uint32_t kind = 0, target = 0;
        if (!read_u32(bytes, hash_offset, kind, error)
            || !read_u32(bytes, hash_offset, target, error)
            || !read_u32(bytes, hash_offset, record.target_index, error)
            || !read_u32(bytes, hash_offset, record.flags, error)
            || !read_hash(bytes, hash_offset, record.value, error)
            || !valid_hash_kind(kind)
            || !valid_hash_target(target)) {
            error = "invalid hash table record";
            return false;
        }
        record.kind = static_cast<HashKind>(kind);
        record.target_kind = static_cast<HashTargetKind>(target);
        loaded_records.push_back(record);
    }
    if (layout_encoding_table == nullptr) {
        error = "missing layout encoding section";
        return false;
    }
    size_t layout_encoding_offset = layout_encoding_table->offset;
    uint32_t layout_encoding_value = 0;
    if (!read_u32(bytes, layout_encoding_offset, layout_encoding_value, error)) return false;
    if (layout_encoding_value != canonical_layout_version) {
        error = "unsupported layout encoding version";
        return false;
    }
    module.layout_encoding_version = layout_encoding_value;
    if (validation_table != nullptr) {
        size_t validation_offset = validation_table->offset;
        if (!read_u32(bytes, validation_offset, module.validation, error)) return false;
        if (module.validation > 2) {
            error = "unsupported validation mode";
            return false;
        }
    }
    if (!validate(module, error)) return false;
    for (const auto &type : module.types) {
        std::vector<Field> fields;
        fields.reserve(type.field_count);
        for (uint32_t i = 0; i < type.field_count; ++i)
            fields.push_back(module.fields[type.field_begin + i]);
        if (!(type.layout_hash == canonical_layout_hash(module, type, fields))) {
            error = "layout hash does not match the canonical layout encoding";
            return false;
        }
    }
    const auto expected_records = hash_table(module);
    if (loaded_records.size() != expected_records.size()) {
        error = "hash table count does not match artifact";
        return false;
    }
    for (size_t i = 0; i < expected_records.size(); ++i) {
        const auto &actual = loaded_records[i];
        const auto &expected = expected_records[i];
        if (actual.kind != expected.kind
            || actual.target_kind != expected.target_kind
            || actual.target_index != expected.target_index
            || actual.flags != expected.flags
            || !(actual.value == expected.value)) {
            error = "hash table record does not match artifact";
            return false;
        }
    }
    if (!(artifact_hash == abi_hash(module))) {
        error = "artifact ABIHash does not match canonical content";
        return false;
    }
    return true;
}

}   // namespace skl::amc

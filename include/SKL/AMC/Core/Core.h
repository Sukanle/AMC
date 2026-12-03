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
#ifndef AMC_CORE_H
#define AMC_CORE_H

#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>
#include <stdbool.h>

#include "SKL/AMC/Export.h"
#include "SKL/AMC/IR/Condition.h"
#include "SKL/MICS/MICS.h"

namespace skl::amc {

struct Hash128 {
    uint64_t lo = 0, hi = 0;
};
SKL_AMC_API bool operator==(Hash128 a, Hash128 b);

enum class TypeKind : uint32_t {
    PRIMITIVE,
    ENUM,
    RECORD,
    POINTER,
    ARRAY,
    FUNC,
    NAMESPACE,   // namespace type
    ALIAS,
};

// A template primary has metadata useful for dependency closure, but it is not
// a concrete native C++ type that can receive a TypeTraits specialization.
constexpr uint32_t type_template_primary = 1;
// A type exposed as an opaque handle: a consumer language sees an explicitly
// sized blob, never the fields. The producer still owns the real definition, so
// "layout is describable" and "fields are accessible" stay separate.
constexpr uint32_t type_opaque = 2;
// A polymorphic C++ record has a vptr/vtable and, often, virtual-base offsets.
// AMC does not model native vtables; call-ABI classification fails closed.
constexpr uint32_t type_polymorphic = 4;
// A C++ record that is not standard-layout (mixed member access, multiple
// bases with members, a base with a non-standard-layout member, ...).
// `offsetof` on such a type is conditionally-supported, and naming a
// non-public member in an expression is ill-formed, so generated check
// headers keep only the size/alignment assertions for it.
constexpr uint32_t type_non_standard_layout = 8;

// Runtime ABI kind for primitive types, independent of the source spelling.
// It captures how the type behaves at the binary boundary: signed/unsigned
// integers by width, floating-point by IEEE/format semantics, and the distinct
// ABI kinds for bool/char/wchar and friends. Two spellings that share an ABI
// (`long`/`long long`, a C `double` and a Rust `f64`) map to the same code.
// Character kinds are split by signedness because C/C++ `char` and `wchar_t`
// have an implementation-defined signedness that is part of the ABI: a
// signed vs unsigned `char` on the same target are different types, and the
// same spelling can differ across targets (aarch64/riscv `char` is unsigned,
// x86/macOS `char` is signed). `char8_t`/`char16_t`/`char32_t` are always
// unsigned and need no split.
enum class PrimitiveABIKind : uint32_t {
    AMC_NONE = 0,
    AMC_VOID,
    AMC_BOOL,
    AMC_CHAR_SIGNED,
    AMC_CHAR_UNSIGNED,
    AMC_SCHAR,
    AMC_UCHAR,
    AMC_CHAR8,
    AMC_CHAR16,
    AMC_CHAR32,
    AMC_WCHAR_SIGNED,
    AMC_WCHAR_UNSIGNED,
    AMC_SINT,
    AMC_UINT,
    AMC_FLOAT,
    AMC_VECTOR,
};

constexpr uint32_t primitive_width_shift = 8;
constexpr uint32_t primitive_width_mask = 0XFFU << primitive_width_shift;
constexpr uint32_t primitive_format_shift = 16;
constexpr uint32_t primitive_format_mask = 0XFFU << primitive_format_shift;
constexpr uint32_t primitive_signed_bit = 1U << 24;

// Floating-point format codes stored in `primitive_format`.
enum class FloatFormat : uint32_t {
    NONE = 0,
    IEEE16,
    BF16,
    IEEE32,
    IEEE64,
    IEEE128,
    X87_80,
    PPC_DOUBLE_DOUBLE,
};

inline uint32_t primitive_abi(
    uint32_t width, PrimitiveABIKind kind, FloatFormat format = FloatFormat::NONE, bool is_signed = false) {
    return static_cast<uint32_t>(kind)
         | (width << primitive_width_shift)
         | (static_cast<uint32_t>(format) << primitive_format_shift)
         | (is_signed ? primitive_signed_bit : 0);
}

// Function flags. The low byte is reserved for call-shape facts; access
// visibility lives in the high bits just like field visibility.
constexpr uint32_t function_variadic = 1u << 0;
constexpr uint32_t function_has_this = 1u << 1;   // non-static C++ member / receiver

// Function calling-convention encodings recorded in `Function::calling_convention`.
// 0 means "unspecified"; the module-level target decides the default.
constexpr uint32_t function_cc_unspecified = 0;
constexpr uint32_t function_cc_c = 1;
constexpr uint32_t function_cc_stdcall = 2;
constexpr uint32_t function_cc_fastcall = 3;
constexpr uint32_t function_cc_thiscall = 4;
constexpr uint32_t function_cc_aarch64_sve = 5;
constexpr uint32_t function_cc_sysv64 = 6;
constexpr uint32_t function_cc_win64 = 7;
constexpr uint32_t function_cc_vectorcall = 8;
constexpr uint32_t function_cc_regcall = 9;

// Field flags are part of the AMC semantic ABI, not Clang implementation details.
constexpr uint32_t field_bitfield = 1;
constexpr uint32_t field_base = 2;
constexpr uint32_t field_visibility_shift = 8;
constexpr uint32_t field_visibility_mask = 3U << field_visibility_shift;
constexpr uint32_t field_bit_offset_shift = 16;
constexpr uint32_t field_bit_width_shift = 24;

enum class Visibility : uint32_t {
    PUBLIC = 0,
    PROTECTED = 1,
    PRIVATE = 2,
    NONE = 3,
};
constexpr uint32_t visibility_flags(Visibility value) { return static_cast<uint32_t>(value) << field_visibility_shift; }
// Sentinel for `Type::string_encoding`: the type has no type-level encoding.
constexpr uint32_t string_encoding_absent = UINT32_MAX;
// ABIX-STD encoding values are 0..12 (see abix_encoding in String.h).
constexpr uint32_t string_encoding_max = 12;

struct Type {
    std::string name;
    TypeKind kind = TypeKind::PRIMITIVE;
    Hash128 id{};
    Hash128 layout_hash{};
    uint32_t size = 0, align = 0, flags = 0;
    uint32_t field_begin = 0, field_count = 0;
    uint32_t array_count = 0;
    // Element TypeID for `TypeKind::array`; zero for non-array types and for
    // array records from artifacts that omit the optional TYPE_ELEMENTS
    // section. Keeping it out of the fixed Type entry keeps that entry stable.
    Hash128 element_type{};
    // Primitive ABI kind for `TypeKind::primitive` (0 = none); see
    // `PrimitiveABIKind` / `primitive_abi`. Kept out of `flags` so it stays a
    // first-class ABI fact rather than a bitmask.
    uint32_t primitive_abi = 0;
    // ABIX-STD string encoding for a typed text view (abix_text_<enc> /
    // abix_owned_text_<enc>). `string_encoding_absent` means the type has no
    // type-level encoding: a dynamic abix_str8/16/32, a non-string type, or an
    // artifact written before TYPE_STRINGS existed. An encoding value is a
    // contract fact: it participates in TypeID, never in LayoutHash/CALL_ABI.
    uint32_t string_encoding = string_encoding_absent;
    // TYPE_STRINGS flags. Zero in the current format; unknown bits fail closed.
    uint32_t string_flags = 0;
};
struct Field {
    Hash128 owner_type{};
    std::string name;
    Hash128 type_id{};
    uint32_t offset = 0, flags = 0;
};
struct Parameter {
    std::string name;
    Hash128 type_id{};
    uint32_t flags = 0;
};
struct Function {
    Hash128 owner_type{};   // zero for a namespace/free function
    std::string name;
    // Linker symbol. Empty means the projection may use `name`; the C++
    // frontend records the mangled name so overloads (including call-shape
    // variants) bind to distinct symbols.
    std::string symbol;
    Hash128 signature{};
    Hash128 return_type{};
    std::vector<Parameter> params;
    uint32_t calling_convention = 0, flags = 0;
};
// Derived call-ABI digest, keyed by the full function identity (logical
// signature plus variadic/this/calling-convention call shape) so overloads that
// share a signature can carry distinct records. Optional; artifacts without
// this section fall back to recomputing the classifier. Not part of ABIHash.
struct CallAbiRecord {
    Hash128 function_identity{};
    uint32_t target = 0;   // ir::CallAbiTarget
    uint32_t reserved = 0;
    Hash128 call_abi{};
};
enum class SymbolKind : uint32_t {
    TYPE,
    FIELD,
    FUNC,
};
struct Symbol {
    std::string name;
    SymbolKind kind = SymbolKind::TYPE;
    uint32_t target_index = 0;
};
enum class HashKind : uint32_t {
    ARTIFACT,
    TYPE_ID,
    LAYOUT,
    SIGNATURE,
};
enum class HashTargetKind : uint32_t {
    MODULE,
    TYPE,
    FUNC,
};
struct HashRecord {
    HashKind kind = HashKind::ARTIFACT;
    HashTargetKind target_kind = HashTargetKind::MODULE;
    uint32_t target_index = 0;
    uint32_t flags = 0;
    Hash128 value{};
};
struct HashDescriptor {
    uint16_t algorithm = 0;
    uint16_t version = 1;
    uint32_t canonical_version = 1;
    uint32_t flags = 0;
};
enum class CompatibilityKind : uint32_t {
    IDENTICAL,
    LAYOUT_COMP,
    MAP_COMP,
    INCOMP,
};
struct CompatibilityRecord {
    Hash128 source_type{}, target_type{};
    CompatibilityKind kind = CompatibilityKind::INCOMP;
    uint32_t map_index = UINT32_MAX;
    uint32_t flags = 0;
};
enum class MapOpcode : uint8_t {
    COPY_FIELD,
    CONVERT_INT,
    CONVERT_FLOAT,
    ADD_DEFAULT,
    SKIP_FIELD,
};
struct MapOperation {
    MapOpcode opcode = MapOpcode::SKIP_FIELD;
    uint32_t source_field = UINT32_MAX, target_field = UINT32_MAX;
    uint32_t source_offset = 0, target_offset = 0, byte_count = 0;
    Hash128 auxiliary{};
};
struct MapRecord {
    Hash128 source_type{};
    Hash128 target_type{};
    std::string source_name, target_name;
    uint32_t operation_begin = 0, operation_count = 0, flags = 0;
    std::vector<MapOperation> operations;
};
struct SourceOrigin {
    Hash128 type_id{};
    std::string file;
    uint32_t line = 0, column = 0;
};

// Ownership semantics of one ABI interaction (a parameter or a return value),
// not a fixed property of a type: the same type may be borrowed by one function
// and owned by another. This is a contract, not a layout fact, so it never
// feeds the layout/ABI identity.
//   unspecified — not declared (also the meaning of an absent record)
//   borrowed    — a non-owning view; the callee/caller must not release it
//   owned       — the receiver takes ownership and must release via `release`
//   copy        — independent data produced by an explicit copy
enum class OwnershipMode : uint32_t {
    UNSPECIFIED = 0,
    BORROWED = 1,
    OWNED = 2,
    COPY = 3,
};

// Release policy: the entry points that create and release a value type. It is
// referenced by an `owned` contract; on its own it is not an ownership label.
struct OwnedType {
    Hash128 type_id{};
    Hash128 create{};
    Hash128 destroy{};
    uint32_t flags = 0;
};

// Which ABI interaction an ownership contract describes.
enum class OwnershipTarget : uint32_t {
    PARAM = 0,
    RETURN = 1,
};

// One ownership contract: the declared mode of a parameter or return value,
// plus the entry point that releases it when the mode is `owned`. It is a
// contract, not a layout fact, so it never feeds the layout/ABI identity.
struct OwnershipContract {
    OwnershipTarget target = OwnershipTarget::PARAM;
    uint32_t target_index = 0;   // global parameter index, or function index for a return
    OwnershipMode mode = OwnershipMode::UNSPECIFIED;
    Hash128 release{};   // release function signature (owned only), or zero
    uint32_t flags = 0;
};

// Where a function reports its status.
enum class StatusSource : uint32_t {
    RETURN_VALUE = 0,
    PARAMETER = 1,
    // The return value is an aggregate carrying the status in one field and the
    // value in another (the ABIX-STD Result layout). `status_parameter` is the
    // status field index and `value_parameter` is the value field index within
    // the returned record, so a Result return binds to the error boundary
    // without a separate out-PARAMETER.
    RETURN_FIELD = 2,
};

// A named error set: the stable identity, optional domain, and the default
// generic condition for the codes it contains. `code_begin`/`code_count` point
// into `ABIModule::error_codes`.
struct ErrorSet {
    Hash128 id{};
    std::string name;
    uint64_t domain = 0;
    int32_t condition = static_cast<int32_t>(GenericCondition::UNKNOWN);
    uint32_t flags = 0;
    uint32_t code_begin = 0;
    uint32_t code_count = 0;
};

// One named code inside an error set. The numeric `value` is the identity used
// by the boundary status; `condition` maps it to a generic condition.
struct ErrorCode {
    Hash128 set_id{};
    std::string name;
    int32_t value = 0;
    int32_t condition = static_cast<int32_t>(GenericCondition::UNKNOWN);
    uint32_t flags = 0;
};

// Stable error-set identity: a content hash over the set name.
SKL_AMC_API Hash128 error_set_identity(std::string_view name);

// Default error domain for contracts AMC emits automatically (for example the
// `[[expose]]` thunks that return an `abix_result_*`). Layout matches the EPCD
// allocation: SKL owner (1), AMC module (0x003), local domain id 1.
inline constexpr uint64_t amc_error_domain = 0x1003000000000001ULL;

// Error boundary contract: how a function reports success/failure and where the
// result value is carried. It lets a consumer turn a C status code into a typed
// result instead of inspecting a bare integer. A contract, not a layout fact.
struct ErrorContract {
    uint32_t function_index = 0;
    StatusSource status_source = StatusSource::RETURN_VALUE;
    uint32_t status_parameter = UINT32_MAX;   // local parameter index, or the
                                              // status field index for return_field
    int64_t success_value = 0;                // status value that means success
    uint32_t value_parameter = UINT32_MAX;    // local parameter index carrying the value, the value field
                                              // index for return_field, or UINT32_MAX when the return
                                              // value itself is the value
    uint64_t domain = 0;                      // v2 error identity domain (required)
    int32_t condition = static_cast<int32_t>(GenericCondition::UNKNOWN);   // EPCD GenericCondition
    Hash128 error_set{};                                                   // optional error-set identity (zero = none)
    uint32_t flags = 0;
};

// ABIX-STD lowering: the result of matching a concrete instantiated type against
// an ABIX-STD boundary contract. Instantiation and lowering are separate stages:
// a successful instantiation does not by itself satisfy a contract.
enum class LoweringKind : uint32_t {
    SEQUENCE_VIEW = 1,
    STRING_VIEW = 2,
    OPTIONAL = 3,
    RESULT = 4,
    CALLBACK = 5,
    RANGE = 6,
    OPAQUE = 7,
    OWNER = 8,
    OWNED_STRING = 9,
    OWNED_SPAN = 10,
};
enum class LoweringStatus : uint32_t {
    DIRECT = 0,          // the concrete type is already the boundary entity
    NEEDS_ADAPTER = 1,   // compatible shape, but a thin adapter must be generated
    UNSUPPORTED = 2,     // cannot be lowered to the contract
};
// Why a lowering landed on its status. Recorded so tools can explain the
// decision (amc check/diff, diagnostics, MCP/Agent) instead of only "incompatible".
enum class LoweringReason : uint32_t {
    OK = 0,
    NOT_A_RECORD,
    FIELD_COUNT,           // not exactly two fields
    MISSING_DATA,          // no pointer/contiguous-data field
    MISSING_LENGHT,        // no unsigned length field
    ELEMENT_MISMATCH,      // pointee element differs from the declared element
    MUTABILITY_MISMATCH,   // a mutable contract needs a non-const pointer
    LENGTH_TYPE,           // length is not an acceptable unsigned integer
    LAYOUT,                // field order/offset/size differ from the canonical view
};
struct LoweringResult {
    Hash128 type_id{};                     // the concrete instantiated type
    Hash128 contract_type{};               // canonical boundary type (equal to type_id when direct)
    uint32_t kind = 0;                     // LoweringKind
    uint32_t status = 0;                   // LoweringStatus
    uint32_t reason = 0;                   // LoweringReason
    uint32_t pointer_field = UINT32_MAX;   // field index of the data pointer within type_id
    uint32_t length_field = UINT32_MAX;    // field index of the length within type_id
};

// A container lowered to a sequence view through accessor functions, for example
// a `std::vector<T>` exposing `data()` and `size()`. The container's internal
// layout is never exposed; AMC generates a thin adapter that calls the accessors.
struct ViewAdapter {
    Hash128 source_type{};     // the container type
    Hash128 target_type{};     // canonical sequence-view type
    Hash128 data_accessor{};   // function signature: const T * (const Source *)
    Hash128 size_accessor{};   // function signature: unsigned length (const Source *)
};

// A non-contiguous container exposed as an iterable range through accessors: a
// length plus indexed access. No contiguous-memory assumption.
struct RangeAdapter {
    Hash128 source_type{};
    Hash128 size_accessor{};   // function signature: unsigned length (const Source *)
    Hash128 at_accessor{};     // function signature: T (const Source *, unsigned index)
};

// Identity of one instantiation request (template + canonical arguments + target
// + frontend), mapped to the concrete entity it produced. This is the request
// identity layer; it is not the concrete ABI identity nor the export symbol name.
struct InstantiationRecord {
    Hash128 request{};
    Hash128 type{};
};

// A pointer type's pointee, recorded so element/contract matching can use ABI
// identity (TypeID) instead of a spelling. Mutability is a separate qualifier,// not part of the base element identity:
// the contract matcher checks it. A pointer without a pointee entry is matched by spelling as a fallback.
constexpr uint32_t pointee_const = 1;
struct PointeeRef {
    Hash128 pointer{};
    Hash128 pointee{};
    uint32_t flags = 0;   // pointee_const when the pointed-to data is read-only
};

// Non-intrusive polymorphism: an interface is an independent cross-language
// contract, not a class hierarchy and not any compiler's native vtable. A
// concrete type implements an interface through generated adapters; the
// interface identity, method identity and implementation binding are separate
// facts (see `plan.md` 3.5/3.6):
//   * Interface Identity  — the named, versioned contract (this record's id);
//   * Method Identity     — (interface_id, slot), with the signature verified
//                           independently, so a name or a matching shape never
//                           by itself makes two interfaces compatible;
//   * Implementation      — how one concrete type reaches each method.
// Like ownership, these are contracts, not layout facts, so they never feed
// the layout/ABI identity.
constexpr uint32_t INTERFACE_METHOD_VIRTUAL = 1;   // adapted from a native virtual method

// One method contract inside an interface. Identity is (interface_id, slot);
// `signature` is the method ABI hash and is validated independently of the
// slot. The parameters/return type are carried so a consumer can build the
// call without reading the provider's private vtable.
struct InterfaceMethod {
    Hash128 interface_id{};
    std::string name;
    Hash128 signature{};
    Hash128 return_type{};
    std::vector<Parameter> parameters;
    uint32_t slot = 0;   // stable dispatch slot, unique within the interface
    uint32_t flags = 0;
};

// A named, versioned interface contract. `id` is a content hash over the
// canonical interface name, version and ordered method signatures, so two
// interfaces that merely share a shape (or a name) stay distinct.
struct InterfaceRecord {
    Hash128 id{};
    std::string name;
    uint32_t version = 1;
    uint32_t method_begin = 0;
    uint32_t method_count = 0;
    uint32_t flags = 0;
};

// How one interface method is reached on one concrete type. `native_function`
// is the signature of the generated/native adapter (or zero when the binding
// is resolved by another mechanism); it never exposes a private vtable slot.
struct MethodBinding {
    Hash128 interface_id{};
    Hash128 method_signature{};
    uint32_t slot = 0;
    Hash128 native_function{};
    uint32_t flags = 0;
};

// A concrete type's implementation of an interface, and the range of method
// bindings that realise it.
struct InterfaceImplementation {
    Hash128 interface_id{};
    Hash128 concrete_type{};
    uint32_t binding_begin = 0;
    uint32_t binding_count = 0;
    uint32_t flags = 0;
};

struct ABIModule {
    std::string package_name, package_version;
    uint32_t arch = 0, os = 0, target_abi = 0, compiler = 1, calling_convention = 0;
    // Layout identity rule recorded by the artifact. Currently always
    // `canonical_layout_version` (Canonical Layout Encoding v2); the required
    // `layout_encoding` section carries it.
    uint32_t layout_encoding_version = 0;
    // Runtime boundary validation policy: 0 none, 1 boundary, 2 debug. It is a
    // code-generation policy, not an ABI fact; it is excluded from TypeID,
    // LayoutHash, CALL_ABI and ABIHash. An artifact without the optional
    // VALIDATION section defaults to `boundary` (1).
    uint32_t validation = 1;
    // Target platform facts used for verification. 0 means "unknown", which is
    // reported as unverifiable rather than assumed compatible.
    uint32_t pointer_bits = 0;   // pointer width in bits
    uint32_t endianness = 0;     // 0 unknown, 1 little, 2 big
    std::vector<Type> types;
    std::vector<Field> fields;
    std::vector<Function> functions;
    std::vector<Symbol> symbols;
    std::vector<CompatibilityRecord> compatibility;
    std::vector<MapRecord> maps;
    // Ownership contract (see `OwnedType` / `OwnershipContract`). Not part of
    // ABI identity.
    std::vector<OwnedType> owned;                      // release-policy registry
    std::vector<OwnershipContract> contracts;          // per-interaction ownership modes
    std::vector<ErrorContract> errors;                 // per-function error boundary
    std::vector<ErrorSet> error_sets;                  // named error-code tables
    std::vector<ErrorCode> error_codes;                // codes, grouped by error set
    std::vector<LoweringResult> lowerings;             // ABIX-STD contract match results
    std::vector<PointeeRef> pointees;                  // pointer -> pointee TypeID
    std::vector<ViewAdapter> view_adapters;            // container -> sequence-view accessors
    std::vector<RangeAdapter> range_adapters;          // container -> iterable range accessors
    std::vector<InstantiationRecord> instantiations;   // instantiation request identity -> concrete type
    // Non-intrusive polymorphism. Independent contracts, not layout facts, so
    // they are excluded from ABI identity.
    std::vector<InterfaceRecord> interfaces;
    std::vector<InterfaceMethod> interface_methods;         // interface method contracts
    std::vector<InterfaceImplementation> implementations;   // concrete type -> interface
    std::vector<MethodBinding> method_bindings;             // method slot -> native adapter
    // Derived per-function call-ABI digests. Optional; excluded from ABIHash.
    std::vector<CallAbiRecord> call_abi;
    // Optional, debug-only: where each type was declared. Not part of ABI
    // identity (excluded from the artifact hash) — it exists so tools can
    // implement go-to-definition TypeID -> source declaration.
    std::vector<SourceOrigin> sources;
};

SKL_AMC_API Hash128 hash_text(std::string_view text, uint64_t domain);

// Nominal type identity. `type_identity(name)` is byte-identical to the
// historical `hash_text(name, 0x54595045)`. When `string_encoding` is present,
// a versioned descriptor (magic + version + name + encoding) is hashed instead,
// so a text encoding is part of the type's identity and not just its name.
constexpr uint16_t type_identity_encoding_version = 1;
SKL_AMC_API Hash128 type_identity(std::string_view name, uint32_t string_encoding = string_encoding_absent);

// ABIX-STD canonical typed-view name -> encoding. Returns false for
// `abix_str8/16/32`, `abix_str_utf8`, non-text types and unknown names.
SKL_AMC_API bool abix_text_encoding(std::string_view name, uint32_t &encoding);

// Set `type.id` from `type.name` and the ABIX-STD typed-view table, and set
// `type.string_encoding` accordingly. Returns `type.id`.
SKL_AMC_API Hash128 assign_type_identity(Type &type);

SKL_AMC_API bool string_encoding_is_known(uint32_t encoding);

// Canonical ABIX-STD name for an encoding value (`utf8`, `cp932`, ...), or
// nullptr for an unknown value. `string_encoding_from_name` is the inverse and
// accepts only the canonical names; aliases such as `latin1` are rejected
// because they name more than one character set.
SKL_AMC_API const char *string_encoding_name(uint32_t encoding);
SKL_AMC_API bool string_encoding_from_name(std::string_view name, uint32_t &encoding);

// Typed borrowed view name for an encoding (`abix_text_gbk`). Returns false for
// an unknown value or `bytes`, which has no typed view.
SKL_AMC_API bool abix_text_type_name(uint32_t encoding, std::string &name);
// Function/method identity. The canonical input is versioned and
// length-prefixed: magic + version + name length + name + parameter count +
// return TypeID + parameter TypeIDs. It deliberately excludes parameter names,
// the owner type and call-ABI facts; those are separate compatibility
// dimensions. `validate` uses `function_identity` (signature + call shape) to
// reject true duplicates while allowing overloads and call-shape variants with
// distinct linker symbols.
constexpr uint64_t signature_domain = 0x5349474E41545552ULL;   // "SIGNATUR"
constexpr uint16_t signature_encoding_version = 2;
SKL_AMC_API Hash128 signature_hash(const Function &);
// Full function identity: the logical signature plus the call-shape facts
// (`variadic`, `this`) and the calling convention. Two functions that share a
// signature but differ only in call shape get distinct identities, so the
// call-ABI record, verification matching and generated names remain unique.
// This is deliberately separate from `signature_hash`: ABIX's
// `poly::method_signature` contract is the logical signature.
constexpr uint64_t function_identity_domain = 0x46554E434944454EULL;   // "FUNCIDEN"
constexpr uint16_t function_identity_encoding_version = 1;
SKL_AMC_API Hash128 function_identity(const Function &);
// Canonical pointer identity: the pointee TypeID plus constness, never the
// source-language spelling. `Node*` and `*mut Node` therefore agree.
SKL_AMC_API Hash128 pointer_type_id(Hash128 pointee, bool is_const);
// Canonical Layout Encoding v2 (ABI-SPEC §11.2): the versioned, structural
// byte encoding shared with ABIX. `canonical_layout_encoding` produces the
// canonical bytes; `canonical_layout_hash` hashes them with the same engine and
// domain as ABIX's `model::canonical_layout_hash`.
constexpr uint16_t canonical_layout_version = 2;
constexpr uint64_t canonical_layout_domain = 0x4C41594F55545632ULL;   // "LAYOUTV2"
SKL_AMC_API std::vector<uint8_t> canonical_layout_encoding(const ABIModule &, const Type &, const std::vector<Field> &);
SKL_AMC_API Hash128 canonical_layout_hash(const ABIModule &, const Type &, const std::vector<Field> &);
// Recompute every type's LayoutHash with CLE v2 and mark the module as using
// that rule. Call after the target facts are final.
SKL_AMC_API void recompute_layout_hashes(ABIModule &);
// The single definition of an interface identity: the canonical name, the
// version and the ordered method signatures, hashed with `hash_text` over a
// versioned, length-prefixed encoding. Both producers (the [[interface]]
// builder and the C++ backend) use this, so a runtime helper and AMC derive the
// same id.
constexpr uint64_t interface_identity_domain = 0x494e544552464143ULL;   // "INTERFAC"
constexpr uint16_t interface_identity_encoding_version = 2;
SKL_AMC_API Hash128 interface_identity(
    const std::string &name, uint32_t version, const std::vector<Hash128> &ordered_method_signatures);
// Stable interface identity: canonical name + version + ordered method
// signatures. Name and shape both contribute, so two interfaces with the same
// methods but different names (or versions) are distinct identities.
SKL_AMC_API Hash128 interface_hash(const InterfaceRecord &, const std::vector<InterfaceMethod> &);
// The ABI signature hash of one interface method, derived the same way as a
// function signature (name + return type + parameter types).
SKL_AMC_API Hash128 method_signature_hash(const InterfaceMethod &);
SKL_AMC_API std::vector<uint8_t> canonical_bytes(const ABIModule &);
SKL_AMC_API Hash128 abi_hash(const ABIModule &);
SKL_AMC_API std::vector<HashRecord> hash_table(const ABIModule &);
SKL_AMC_API bool build_compatibility(const ABIModule &, const ABIModule &, ABIModule &, std::string &error);
SKL_AMC_API const char *compatibility_name(CompatibilityKind);
SKL_AMC_API bool validate(const ABIModule &, std::string &error);
// An explicit symbol list is a contract, not a filter: every entry must name a
// declaration that exists in `module`. A listed name that resolves to nothing
// (a typo, a rename, a symbol removed by conditional compilation) fails with
// `symbol '<name>' was not found in the imported files` instead of silently
// shrinking the exported surface. Matching is qualified or short-name, and a
// field name resolves its owner type.
SKL_AMC_API bool resolve_symbols(const ABIModule &, const std::vector<std::string> &symbols, std::string &error);
SKL_AMC_API bool project_symbols(
    const ABIModule &, const std::vector<std::string> &symbols, ABIModule &, std::string &error);

// ABIX-STD lowering: match a concrete instantiated type against the
// `sequence-view` contract. Returns the result (never fails): `direct` when the
// type is already the boundary entity, `needs_adapter` when the shape is
// compatible but a thin adapter must be generated, `unsupported` otherwise.
// The element is matched by pointee TypeID when `element_id` is set (and the
// pointer has a recorded pointee), otherwise by `element_spelling`; empty means
// "do not check the element". `contract_mutable` requires a non-const pointer.
SKL_AMC_API LoweringResult evaluate_sequence_view(const ABIModule &module, Hash128 type_id, Hash128 element_id,
    const std::string &element_spelling, bool contract_mutable);

// Match a concrete type against the `string-view` contract: `{ data, length,
// encoding }`, with the code unit matched by pointee TypeID.
SKL_AMC_API LoweringResult evaluate_string_view(const ABIModule &module, Hash128 type_id, Hash128 element_id,
    const std::string &element_spelling, bool contract_mutable);

// P1 contracts (value layouts matched by shape + element TypeID).
SKL_AMC_API LoweringResult evaluate_optional(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling);
SKL_AMC_API LoweringResult evaluate_result(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling);
SKL_AMC_API LoweringResult evaluate_owner(const ABIModule &module, Hash128 type_id);
SKL_AMC_API LoweringResult evaluate_owned_string(const ABIModule &module, Hash128 type_id);
SKL_AMC_API LoweringResult evaluate_owned_span(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling);
SKL_AMC_API LoweringResult evaluate_callback(const ABIModule &module, Hash128 type_id);

// Mark a type as an intentionally opaque handle (Map / Set / Deque / custom
// containers): its layout is not exposed and it is used through accessors.
SKL_AMC_API LoweringResult evaluate_opaque(const ABIModule &module, Hash128 type_id);

// Resolve a type spelling (for example `int`) to a TypeID by normalized name,
// or a zero Hash128 when not found. `const int` and `int` resolve together.
SKL_AMC_API Hash128 find_type_id_by_spelling(const ABIModule &module, const std::string &spelling);

SKL_AMC_API bool write_abix(const ABIModule &, const std::string &path, std::string &error);
SKL_AMC_API bool read_abix(const std::string &path, ABIModule &, std::string &error);
SKL_AMC_API std::string type_kind_name(TypeKind);
// Returns the recorded declaration site of a type, or nullptr.
SKL_AMC_API const SourceOrigin *find_source_origin(const ABIModule &, Hash128 type_id);

}   // namespace skl::amc

#endif

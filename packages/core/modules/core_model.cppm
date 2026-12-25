// Native interface partition `model` of skl.amc.core.
// Written by tools/gen_native_core.py.
module;
#include "SKL/AMC/Macros.h"
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "SKL/AMC/Support/OwnerLayoutMacros.h"
#include "SKL/AMC/ErrorMacros.h"
#include "SKL/EPCD/Macros.h"

export module skl.amc.core:model;

export import :base;
export import :support;

import std.compat;
import skl.mics;

export namespace skl::amc {

// Generic error condition for an error boundary. The numeric values mirror
// `skl::epcd::GenericCondition` and are frozen: they are part of the boundary
// protocol and must never be renumbered.
enum class GenericCondition : int32_t {
    UNKNOWN = -1,
    NONE = 0,
    ADDRESS_FAMILY_NOT_SUPPORTED = 1,
    ADDRESS_IN_USE = 2,
    ADDRESS_NOT_AVAILABLE = 3,
    ALREADY_CONNECTED = 4,
    ARGUMENT_LIST_TOO_LONG = 5,
    ARGUMENT_OUT_OF_DOMAIN = 6,
    BAD_ADDRESS = 7,
    BAD_FILE_DESCRIPTOR = 8,
    BAD_MESSAGE = 9,
    BROKEN_PIPE = 10,
    CONNECTION_ABORTED = 11,
    CONNECTION_ALREADY_IN_PROGRESS = 12,
    CONNECTION_REFUSED = 13,
    CONNECTION_RESET = 14,
    CROSS_DEVICE_LINK = 15,
    DESTINATION_ADDRESS_REQUIRED = 16,
    DEVICE_OR_RESOURCE_BUSY = 17,
    DIRECTORY_NOT_EMPTY = 18,
    EXECUTABLE_FORMAT_ERROR = 19,
    FILE_EXISTS = 20,
    FILE_TOO_LARGE = 21,
    FILENAME_TOO_LONG = 22,
    FUNCTION_NOT_SUPPORTED = 23,
    HOST_UNREACHABLE = 24,
    IDENTIFIER_REMOVED = 25,
    ILLEGAL_BYTE_SEQUENCE = 26,
    INAPPROPRIATE_IO_CONTROL_OPERATION = 27,
    INTERRUPTED = 28,
    INVALID_ARGUMENT = 29,
    INVALID_SEEK = 30,
    IO_ERROR = 31,
    IS_A_DIRECTORY = 32,
    MESSAGE_SIZE = 33,
    NETWORK_DOWN = 34,
    NETWORK_RESET = 35,
    NETWORK_UNREACHABLE = 36,
    NO_BUFFER_SPACE = 37,
    NO_CHILD_PROCESS = 38,
    NO_LINK = 39,
    NO_LOCK_AVAILABLE = 40,
    NO_MESSAGE_AVAILABLE = 41,
    NO_MESSAGE = 42,
    NO_PROTOCOL_OPTION = 43,
    NO_SPACE_ON_DEVICE = 44,
    NO_STREAM_RESOURCES = 45,
    NO_SUCH_DEVICE_OR_ADDRESS = 46,
    NO_SUCH_DEVICE = 47,
    NO_SUCH_FILE_OR_DIRECTORY = 48,
    NO_SUCH_PROCESS = 49,
    NOT_A_DIRECTORY = 50,
    NOT_A_SOCKET = 51,
    NOT_A_STREAM = 52,
    NOT_CONNECTED = 53,
    NOT_ENOUGH_MEMORY = 54,
    NOT_SUPPORTED = 55,
    OPERATION_CANCELED = 56,
    OPERATION_IN_PROGRESS = 57,
    OPERATION_NOT_PERMITTED = 58,
    OPERATION_NOT_SUPPORTED = 59,
    OPERATION_WOULD_BLOCK = 60,
    OWNER_DEAD = 61,
    PERMISSION_DENIED = 62,
    PROTOCOL_ERROR = 63,
    PROTOCOL_NOT_SUPPORTED = 64,
    READ_ONLY_FILE_SYSTEM = 65,
    RESOURCE_DEADLOCK_WOULD_OCCUR = 66,
    RESOURCE_UNAVAILABLE_TRY_AGAIN = 67,
    RESULT_OUT_OF_RANGE = 68,
    STATE_NOT_RECOVERABLE = 69,
    STREAM_TIMEOUT = 70,
    TEXT_FILE_BUSY = 71,
    TIMED_OUT = 72,
    TOO_MANY_FILES_OPEN_IN_SYSTEM = 73,
    TOO_MANY_FILES_OPEN = 74,
    TOO_MANY_LINKS = 75,
    TOO_MANY_SYMBOLIC_LINK_LEVELS = 76,
    VALUE_TOO_LARGE = 77,
    WRONG_PROTOCOL_TYPE = 78,
};

// Parses an EPCD/`std::errc` spelling such as `invalid_argument`,
// `std::errc::invalid_argument` or `GenericCondition::INVALID_ARGUMENT`.
// Returns nullopt for an unknown spelling.
std::optional<GenericCondition> parse_generic_condition(std::string_view text) noexcept;

// Stable diagnostic spelling for a condition, or `"unknown"` for an
// unrecognized numeric value.
const char *generic_condition_name(GenericCondition condition) noexcept;

}   // namespace skl::amc

export namespace skl::amc {

struct Hash128 {
    uint64_t lo = 0, hi = 0;
};
bool operator==(Hash128 a, Hash128 b);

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
constexpr uint32_t function_variadic = 1U << 0;
constexpr uint32_t function_has_this = 1U << 1;   // non-static C++ member / receiver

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
Hash128 error_set_identity(std::string_view name);

// Default error domain for contracts AMC emits automatically (for example the
// `[[bring]]` thunks that return an `abix_result_*`). Layout matches the EPCD
// allocation: SKL owner (1), AMC module (0x003), local domain id 1.
inline constexpr uint64_t amc_error_domain = 0X1003000000000001ULL;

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

// Plugin policy: the distribution facts a module declares in `[plugin]`,
// `[[requires]]` and `[[provides]]`. A tier decides which gates run, not what
// the contract is, so this never enters TypeID, LayoutHash, CALL_ABI or
// ABIHash, and it is not serialized into the .abix image. The offline sidecar
// (`.abix.meta`) and the generated `abix_plugin_query` are its only outputs.
enum class PluginTier : uint32_t {
    NONE = 0,   // no [plugin]: a leaf module, legal with no plugin manifest
    T3 = 3,     // native seam through declared interfaces
    T4 = 4,     // native internals, pinned to one host build
};

enum class MetadataTransport : uint32_t {
    EMBEDDED = 0,
    ENCRYPTED = 1,
    SIDECAR = 2,
};

enum class ImageLayout : uint32_t {
    STANDARD = 0,
    VIRTUALIZED = 1,
};

struct SemVer {
    uint32_t major = 0, minor = 0, patch = 0;
};

inline bool operator==(const SemVer &lhs, const SemVer &rhs) noexcept {
    return lhs.major == rhs.major && lhs.minor == rhs.minor && lhs.patch == rhs.patch;
}
inline bool operator<(const SemVer &lhs, const SemVer &rhs) noexcept {
    if (lhs.major != rhs.major) return lhs.major < rhs.major;
    if (lhs.minor != rhs.minor) return lhs.minor < rhs.minor;
    return lhs.patch < rhs.patch;
}

// One `[[requires]]` entry: an interface the host artifact must provide.
struct PluginRequirement {
    std::string interface_name;
    SemVer min_version{};
    SemVer max_version{};
    bool any_version = false;
    bool pinned = false;   // `abi_hash` present
    Hash128 abi_hash{};
};

// One `[[provides]]` entry: an interface defined by this artifact. The name is
// resolved against `[[interface]]` at build time and never guessed.
struct PluginCapability {
    std::string interface_name;
};

struct PluginPolicy {
    bool present = false;
    PluginTier tier = PluginTier::NONE;
    std::string host;   // path or artifact name of the host artifact
    bool has_host_build_id = false;
    Hash128 host_build_id{};
    std::string loader;   // host registry loader_id; informational for AMC
    MetadataTransport metadata_transport = MetadataTransport::EMBEDDED;
    ImageLayout image_layout = ImageLayout::STANDARD;
    std::vector<PluginRequirement> requirements;
    std::vector<PluginCapability> provides;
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
    // Distribution policy declared by `[plugin]`. Not an ABI fact, so it is
    // excluded from ABIHash and from the .abix image; `.abix.meta` carries it.
    PluginPolicy plugin;
    // Derived per-function call-ABI digests. Optional; excluded from ABIHash.
    std::vector<CallAbiRecord> call_abi;
    // Optional, debug-only: where each type was declared. Not part of ABI
    // identity (excluded from the artifact hash) — it exists so tools can
    // implement go-to-definition TypeID -> source declaration.
    std::vector<SourceOrigin> sources;
};

Hash128 hash_text(std::string_view text, uint64_t domain);

// Nominal type identity. `type_identity(name)` is byte-identical to the
// historical `hash_text(name, 0x54595045)`. When `string_encoding` is present,
// a versioned descriptor (magic + version + name + encoding) is hashed instead,
// so a text encoding is part of the type's identity and not just its name.
constexpr uint16_t type_identity_encoding_version = 1;
Hash128 type_identity(std::string_view name, uint32_t string_encoding = string_encoding_absent);

// ABIX-STD canonical typed-view name -> encoding. Returns false for
// `abix_str8/16/32`, `abix_str8`, non-text types and unknown names.
bool abix_text_encoding(std::string_view name, uint32_t &encoding);

// Set `type.id` from `type.name` and the ABIX-STD typed-view table, and set
// `type.string_encoding` accordingly. Returns `type.id`.
Hash128 assign_type_identity(Type &type);

bool string_encoding_is_known(uint32_t encoding);

// Canonical ABIX-STD name for an encoding value (`utf8`, `cp932`, ...), or
// nullptr for an unknown value. `string_encoding_from_name` is the inverse and
// accepts only the canonical names; aliases such as `latin1` are rejected
// because they name more than one character set.
const char *string_encoding_name(uint32_t encoding);
bool string_encoding_from_name(std::string_view name, uint32_t &encoding);

// Typed borrowed view name for an encoding (`abix_text_gbk`). Returns false for
// an unknown value or `bytes`, which has no typed view.
bool abix_text_type_name(uint32_t encoding, std::string &name);
// Function/method identity. The canonical input is versioned and
// length-prefixed: magic + version + name length + name + parameter count +
// return TypeID + parameter TypeIDs. It deliberately excludes parameter names,
// the owner type and call-ABI facts; those are separate compatibility
// dimensions. `validate` uses `function_identity` (signature + call shape) to
// reject true duplicates while allowing overloads and call-shape variants with
// distinct linker symbols.
constexpr uint64_t signature_domain = 0X5349474E41545552ULL;   // "SIGNATUR"
constexpr uint16_t signature_encoding_version = 2;
Hash128 signature_hash(const Function &);
// Full function identity: the logical signature plus the call-shape facts
// (`variadic`, `this`) and the calling convention. Two functions that share a
// signature but differ only in call shape get distinct identities, so the
// call-ABI record, verification matching and generated names remain unique.
// This is deliberately separate from `signature_hash`: ABIX's
// `poly::method_signature` contract is the logical signature.
constexpr uint64_t function_identity_domain = 0X46554E434944454EULL;   // "FUNCIDEN"
constexpr uint16_t function_identity_encoding_version = 1;
Hash128 function_identity(const Function &);
// Canonical pointer identity: the pointee TypeID plus constness, never the
// source-language spelling. `Node*` and `*mut Node` therefore agree.
Hash128 pointer_type_id(Hash128 pointee, bool is_const);
// Canonical Layout Encoding v2 (ABI-SPEC §11.2): the versioned, structural
// byte encoding shared with ABIX. `canonical_layout_encoding` produces the
// canonical bytes; `canonical_layout_hash` hashes them with the same engine and
// domain as ABIX's `model::canonical_layout_hash`.
constexpr uint16_t canonical_layout_version = 2;
constexpr uint64_t canonical_layout_domain = 0X4C41594F55545632ULL;   // "LAYOUTV2"
std::vector<uint8_t> canonical_layout_encoding(const ABIModule &, const Type &, const std::vector<Field> &);
Hash128 canonical_layout_hash(const ABIModule &, const Type &, const std::vector<Field> &);
// Recompute every type's LayoutHash with CLE v2 and mark the module as using
// that rule. Call after the target facts are final.
void recompute_layout_hashes(ABIModule &);
// The single definition of an interface identity: the canonical name, the
// version and the ordered method signatures, hashed with `hash_text` over a
// versioned, length-prefixed encoding. Both producers (the [[interface]]
// builder and the C++ backend) use this, so a runtime helper and AMC derive the
// same id.
constexpr uint64_t interface_identity_domain = 0X494E544552464143ULL;   // "INTERFAC"
constexpr uint16_t interface_identity_encoding_version = 2;
Hash128 interface_identity(
    const std::string &name, uint32_t version, const std::vector<Hash128> &ordered_method_signatures);
// Stable interface identity: canonical name + version + ordered method
// signatures. Name and shape both contribute, so two interfaces with the same
// methods but different names (or versions) are distinct identities.
Hash128 interface_hash(const InterfaceRecord &, const std::vector<InterfaceMethod> &);
// The ABI signature hash of one interface method, derived the same way as a
// function signature (name + return type + parameter types).
Hash128 method_signature_hash(const InterfaceMethod &);
std::vector<uint8_t> canonical_bytes(const ABIModule &);
Hash128 abi_hash(const ABIModule &);
std::vector<HashRecord> hash_table(const ABIModule &);
bool build_compatibility(const ABIModule &, const ABIModule &, ABIModule &, std::string &error);
const char *compatibility_name(CompatibilityKind);
bool validate(const ABIModule &, std::string &error);
// An explicit symbol list is a contract, not a filter: every entry must name a
// declaration that exists in `module`. A listed name that resolves to nothing
// (a typo, a rename, a symbol removed by conditional compilation) fails with
// `symbol '<name>' was not found in the imported files` instead of silently
// shrinking the exported surface. Matching is qualified or short-name, and a
// field name resolves its owner type.
bool resolve_symbols(const ABIModule &, const std::vector<std::string> &symbols, std::string &error);

// The symbol table a wire artifact carries: explicit symbols when present,
// otherwise one deterministic entry per type/field/function with unique names.
// Metadata and projection writers use the same effective table as `.abix`.
std::vector<Symbol> effective_symbols(const ABIModule &);
bool project_symbols(const ABIModule &, const std::vector<std::string> &symbols, ABIModule &, std::string &error);

// ABIX-STD lowering: match a concrete instantiated type against the
// `sequence-view` contract. Returns the result (never fails): `direct` when the
// type is already the boundary entity, `needs_adapter` when the shape is
// compatible but a thin adapter must be generated, `unsupported` otherwise.
// The element is matched by pointee TypeID when `element_id` is set (and the
// pointer has a recorded pointee), otherwise by `element_spelling`; empty means
// "do not check the element". `contract_mutable` requires a non-const pointer.
LoweringResult evaluate_sequence_view(const ABIModule &module, Hash128 type_id, Hash128 element_id,
    const std::string &element_spelling, bool contract_mutable);

// Match a concrete type against the `string-view` contract: `{ data, length,
// encoding }`, with the code unit matched by pointee TypeID.
LoweringResult evaluate_string_view(const ABIModule &module, Hash128 type_id, Hash128 element_id,
    const std::string &element_spelling, bool contract_mutable);

// P1 contracts (value layouts matched by shape + element TypeID).
LoweringResult evaluate_optional(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling);
LoweringResult evaluate_result(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling);
LoweringResult evaluate_owner(const ABIModule &module, Hash128 type_id);
LoweringResult evaluate_owned_string(const ABIModule &module, Hash128 type_id);
LoweringResult evaluate_owned_span(
    const ABIModule &module, Hash128 type_id, Hash128 element_id, const std::string &element_spelling);
LoweringResult evaluate_callback(const ABIModule &module, Hash128 type_id);

// Mark a type as an intentionally opaque handle (Map / Set / Deque / custom
// containers): its layout is not exposed and it is used through accessors.
LoweringResult evaluate_opaque(const ABIModule &module, Hash128 type_id);

// Resolve a type spelling (for example `int`) to a TypeID by normalized name,
// or a zero Hash128 when not found. `const int` and `int` resolve together.
Hash128 find_type_id_by_spelling(const ABIModule &module, const std::string &spelling);

bool write_abix(const ABIModule &, const std::string &path, std::string &error);
bool read_abix(const std::string &path, ABIModule &, std::string &error);
// LLVM-free image I/O: serialize into memory / parse from a caller buffer. The
// path overloads above are the convenience wrappers in `core_io`.
bool write_abix_bytes(const ABIModule &, std::vector<uint8_t> &out, std::string &error);
bool read_abix_bytes(std::string_view bytes, ABIModule &, std::string &error);
std::string type_kind_name(TypeKind);
// Returns the recorded declaration site of a type, or nullptr.
const SourceOrigin *find_source_origin(const ABIModule &, Hash128 type_id);

}   // namespace skl::amc

export namespace skl::amc {

// Options controlling what `amc adapter` emits.
struct AdapterOptions {
    // Emit `abix::adapter<Source, Target>` specializations on the generated C++
    // projection types (`<namespace>::<symbol>_ABIX`). Requires the projection
    // header to be included before the adapter, guarded by ABIX_ADAPTER_TYPED.
    bool typed = false;
    std::string typed_namespace = "skl::amc::generated";
    // Emit a C ABI shim (`abix_adapter_apply`) so the generated adapter can be
    // compiled into a standalone shared library.
    bool shim = false;
};

// AI-PA: generate a standalone C++ ABI adapter from a compatibility report.
//
// `report` is the output of build_compatibility(source, target, report): its
// `maps` carry the field-level mapping (copy_field / add_default / skip_field /
// convert_int / convert_float). The generated header applies each mapping from
// raw source memory to raw target memory, so it works without the C++
// projections being present. Integer and floating-point widening/narrowing are
// emitted as casts; unsignedness is not tracked by the model, so casts go
// through signed intermediates.
std::string generate_adapter(const ABIModule &source, const ABIModule &target, const ABIModule &report,
    const AdapterOptions &options, std::string &error);

// Convenience overload using the default options (no typed specializations).
inline std::string generate_adapter(
    const ABIModule &source, const ABIModule &target, const ABIModule &report, std::string &error) {
    return generate_adapter(source, target, report, AdapterOptions{}, error);
}

// C identifier for a qualified ABIX name (`a::B` -> `a_B`).
std::string adapter_symbol(std::string_view name);

}   // namespace skl::amc

// Warning banner emitted at the top of every AMC-generated file (similar to
// Qt's MOC). It lives in Core rather than in a single language backend so that
// every generator — the language backends (`AMC/src/Lang/*`) and the Core
// generators (`Adapter.cpp`, `Lua.cpp`) — shares one wording and one place to
// change it.
//
// Design principle: the shared macro only answers "what is this file, why must
// I not edit it, and where should I change instead". Generator identity, ABI
// target information, and file-purpose explanations belong in file-specific
// comments that follow this banner, not in the macro itself.
//
// The comment marker is a macro parameter rather than a hard-coded `//`, so
// every generator spells its own output language's comment syntax:
//
//   AMC_GENERATED_FILE_WARNING("//")   // C++ / Rust / Zig
//   AMC_GENERATED_FILE_WARNING("--")   // Lua
//
// Expanding to a run of adjacent string literals means it can be concatenated
// (or streamed) directly into a larger emission call. The trailing marker line
// separates the banner from the file-specific comments that follow.

SKL_RFS_ENUM(skl::amc::TypeKind)
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::PRIMITIVE, "primitive")
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::ENUM, "enum")
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::RECORD, "record")
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::POINTER, "pointer")
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::ARRAY, "array")
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::FUNC, "function")
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::NAMESPACE, "namespace")
SKL_RFS_ENUM_VALUE(skl::amc::TypeKind::ALIAS, "alias")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::PrimitiveABIKind)
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_NONE, "none")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_VOID, "void")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_BOOL, "bool")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_CHAR_SIGNED, "char_signed")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_CHAR_UNSIGNED, "char_unsigned")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_SCHAR, "schar")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_UCHAR, "uchar")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_CHAR8, "char8")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_CHAR16, "char16")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_CHAR32, "char32")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_WCHAR_SIGNED, "wchar_signed")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_WCHAR_UNSIGNED, "wchar_unsigned")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_SINT, "sint")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_UINT, "uint")
SKL_RFS_ENUM_VALUE(skl::amc::PrimitiveABIKind::AMC_FLOAT, "floating")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::FloatFormat)
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::NONE, "none")
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::IEEE16, "ieee16")
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::BF16, "bf16")
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::IEEE32, "ieee32")
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::IEEE64, "ieee64")
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::IEEE128, "ieee128")
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::X87_80, "x87_80")
SKL_RFS_ENUM_VALUE(skl::amc::FloatFormat::PPC_DOUBLE_DOUBLE, "ppc_double_double")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::MapOpcode)
SKL_RFS_ENUM_VALUE(skl::amc::MapOpcode::COPY_FIELD, "copy_field")
SKL_RFS_ENUM_VALUE(skl::amc::MapOpcode::CONVERT_INT, "convert_int")
SKL_RFS_ENUM_VALUE(skl::amc::MapOpcode::CONVERT_FLOAT, "convert_float")
SKL_RFS_ENUM_VALUE(skl::amc::MapOpcode::ADD_DEFAULT, "add_default")
SKL_RFS_ENUM_VALUE(skl::amc::MapOpcode::SKIP_FIELD, "skip_field")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::StatusSource)
SKL_RFS_ENUM_VALUE(skl::amc::StatusSource::RETURN_VALUE, "return_value")
SKL_RFS_ENUM_VALUE(skl::amc::StatusSource::PARAMETER, "parameter")
SKL_RFS_ENUM_VALUE(skl::amc::StatusSource::RETURN_FIELD, "return_field")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::LoweringStatus)
SKL_RFS_ENUM_VALUE(skl::amc::LoweringStatus::DIRECT, "direct")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringStatus::NEEDS_ADAPTER, "needs_adapter")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringStatus::UNSUPPORTED, "unsupported")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::LoweringReason)
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::OK, "ok")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::NOT_A_RECORD, "not_a_record")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::FIELD_COUNT, "field_count")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::MISSING_DATA, "missing_data")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::MISSING_LENGHT, "missing_length")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::ELEMENT_MISMATCH, "element_mismatch")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::MUTABILITY_MISMATCH, "mutability_mismatch")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::LENGTH_TYPE, "length_type")
SKL_RFS_ENUM_VALUE(skl::amc::LoweringReason::LAYOUT, "layout")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::CompatibilityKind)
SKL_RFS_ENUM_VALUE(skl::amc::CompatibilityKind::IDENTICAL, "identical")
SKL_RFS_ENUM_VALUE(skl::amc::CompatibilityKind::LAYOUT_COMP, "layout_compatible")
SKL_RFS_ENUM_VALUE(skl::amc::CompatibilityKind::MAP_COMP, "map_compatible")
SKL_RFS_ENUM_VALUE(skl::amc::CompatibilityKind::INCOMP, "incompatible")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::OwnershipMode)
SKL_RFS_ENUM_VALUE(skl::amc::OwnershipMode::UNSPECIFIED, "unspecified")
SKL_RFS_ENUM_VALUE(skl::amc::OwnershipMode::BORROWED, "borrowed")
SKL_RFS_ENUM_VALUE(skl::amc::OwnershipMode::OWNED, "owned")
SKL_RFS_ENUM_VALUE(skl::amc::OwnershipMode::COPY, "copy")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::SymbolKind)
SKL_RFS_ENUM_VALUE(skl::amc::SymbolKind::TYPE, "type")
SKL_RFS_ENUM_VALUE(skl::amc::SymbolKind::FIELD, "field")
SKL_RFS_ENUM_VALUE(skl::amc::SymbolKind::FUNC, "function")
SKL_RFS_ENUM()

// Semantic model for C++ source entities. This layer is deliberately separate
// from the ABI model: it keeps source-level type/overload/template/lifetime
// facts, while lowering derives the ABI entities consumed by the backends.
//
// The model is populated from Clang; AMC never re-implements template argument
// deduction, overload resolution, SFINAE, constraints or constexpr evaluation.
export namespace skl::amc::semantic {

enum class DeclarationKind : uint32_t {
    NAMESPACE,
    RECORD,
    ENUM,
    FIELD,
    FUNC,
    METHOD,
    CREATE,
    DESTORY,
    TEMPLATE,
    CONCEPT,
    TYPEDEF,
    VARIABLE,
};

enum class SemanticTypeKind : uint32_t {
    BUILTIN,
    POINTER,
    LVREF,   // lvalue reference,
    RVREF,   // rvalue reference,
    ARRAY,
    RECORD,
    ENUM,
    FUNC,
    MEMPTR,     // member pointer
    TEMPARAM,   // template parameter
    TEMINST,    // template instance
    DEPEND,
    UNKNOWN,
};

// Ownership is an interaction-level property, not a type property. STL mapping
// is one source of these facts; it never defines lifetime on its own.
enum class OwnershipKind : uint32_t {
    UNSPECIFIED,
    BORROWED,
    OWNED,
    SHARED,
    OPAQUE,
    TRANSFERRED,
};

enum class LifetimeKind : uint32_t {
    UNKNOWN,
    STATIC,
    CALLER,
    OWNER,
    SCOPE,
};

enum class InteractionKind : uint32_t {
    PARAM,
    RETURN,
};

enum class SemanticFuncKind : uint32_t {
    FREE,
    MEMBER,
    CREATE,
    DESTORY,
    OPETATOR,
    CONVERSION,
};

enum class TemplateTypeKind : uint32_t {
    FUNC,
    CLASS,
    ALIAS,
    VARIABLE
};

enum class TemplateParamKind : uint32_t {
    TYPE,
    NON,
    TEMPLATE,   // template template
};

enum class TemplateArgKind : uint32_t {
    TYPE,
    INTEGRAL,
    TEMPLATE,
    PACK,
    OTHER,
};

enum class InstOrigin : uint32_t {
    IMPLICIT_COMPILER,   // Clang already instantiated
    EXPLICIT_SOURCE,     // explicit instantiation in source
    AMC_REQUESTED,       // AMC generated TU
    CONFIG_REQUESTED,    // [[instantiate]]
};

enum class ValueCategory : uint32_t {
    VALUE,
    LVALUE,
    XVALUE,
};

enum class Mutability : uint32_t {
    IMMUTABLE,
    MUTABLE,
};

// Strongly typed identities. The tag prevents mixing a semantic type id with a
// function or template id while keeping the underlying 128-bit key shared with
// the artifact layer.
template<typename Tag>
struct Id {
    Hash128 value{};

    [[nodiscard]] bool valid() const noexcept { return value.lo != 0 || value.hi != 0; }

    friend bool operator==(const Id &a, const Id &b) noexcept { return a.value == b.value; }
    friend bool operator!=(const Id &a, const Id &b) noexcept { return !(a == b); }
    friend bool operator<(const Id &a, const Id &b) noexcept {
        return a.value.lo == b.value.lo ? a.value.hi < b.value.hi : a.value.lo < b.value.lo;
    }
};

struct SemanticTypeTag;
struct SemanticFunctionTag;
struct TemplateDeclTag;
struct TemplateInstanceTag;

using SemanticTypeId = Id<SemanticTypeTag>;
using SemanticFuncId = Id<SemanticFunctionTag>;
using TemplateDeclId = Id<TemplateDeclTag>;
using TemplateInstId = Id<TemplateInstanceTag>;

struct SourceLocation {
    std::string file;
    uint32_t line = 0;
    uint32_t column = 0;
    uint32_t offset = 0;
};

struct Qualifiers {
    bool is_const = false;
    bool is_volatile = false;
    bool is_restrict = false;

    friend bool operator==(const Qualifiers &a, const Qualifiers &b) noexcept {
        return a.is_const == b.is_const && a.is_volatile == b.is_volatile && a.is_restrict == b.is_restrict;
    }
};

struct SemanticType {
    SemanticTypeId id{};
    SemanticTypeKind kind = SemanticTypeKind::UNKNOWN;
    std::string qualified;   // canonical, source-level
    Qualifiers qualifiers;
    SemanticTypeId canonical{};   // canonical semantic type id
    SemanticTypeId element{};     // pointee / element / underlying
    TemplateInstId template_inst{};
    Hash128 abi_type{};   // direct ABI TypeID link (written by the frontend)
    SourceLocation source;
    uint32_t flags = 0;
};

struct TemplateParam {
    TemplateParamKind kind = TemplateParamKind::TYPE;
    uint32_t index = 0;
    std::string name;
    Hash128 default_argument{};      // zero when absent
    Hash128 constraint{};            // normalized constraint key, zero when absent
    std::string constraint_source;   // source text for diagnostics
};

struct TemplateDecl {
    TemplateDeclId id{};
    TemplateTypeKind kind = TemplateTypeKind::FUNC;
    std::string qualified_name;
    std::vector<TemplateParam> parameters;
    std::string requires_source;   // source text for diagnostics
    Hash128 requires_hash{};       // normalized requires clause
    SourceLocation source;
};

struct TemplateArg {
    TemplateArgKind kind = TemplateArgKind::TYPE;
    SemanticTypeId type{};
    int64_t value = 0;
    TemplateDeclId template_decl{};
    Hash128 canonical{};   // canonical key for packs / other arguments
};

struct ConstraintResult {
    bool evaluated = false;
    bool satisfied = false;
    std::string reason;
};

struct TemplateInst {
    TemplateInstId id{};
    TemplateDeclId declaration{};
    std::vector<TemplateArg> args;
    InstOrigin origin = InstOrigin::IMPLICIT_COMPILER;
    ConstraintResult constraint;
    Hash128 result{};   // SemanticTypeId or SemanticFunctionId
    bool is_explicit_specialization = false;
    SourceLocation source;
};

struct SemanticParam {
    std::string name;
    SemanticTypeId type{};
    ValueCategory category = ValueCategory::VALUE;
    std::string default_value;
    bool is_variadic = false;
};

struct SemanticFunc {
    SemanticFuncId id{};
    SemanticFuncKind kind = SemanticFuncKind::FREE;
    std::string qualified;
    std::string unqualified;
    SemanticTypeId owner{};   // zero for free functions
    SemanticTypeId return_type{};
    std::vector<SemanticParam> params;
    Qualifiers qualifiers;
    ValueCategory ref_qualifier = ValueCategory::VALUE;
    bool is_variadic = false;
    bool is_noexcept = false;
    bool is_static = false;
    bool is_virtual = false;
    bool is_constexpr = false;
    bool is_template_primary = false;
    TemplateInstId template_instance{};
    Hash128 abi_signature{};   // direct ABI signature link (written by the frontend)
    ConstraintResult constraint;
    SourceLocation source;
};

struct SemanticBase {
    SemanticTypeId type{};
    uint32_t bit_offset = 0;
    Visibility visibility = Visibility::NONE;
    bool is_virtual = false;
};

struct SemanticField {
    std::string name;
    SemanticTypeId type{};
    uint32_t bit_offset = 0;
    uint32_t bit_width = 0;   // 0 = not a bitfield
    Visibility visibility = Visibility::NONE;
    bool is_static = false;
    bool is_mutable = false;
};

struct SemanticRecord {
    SemanticTypeId type{};
    std::vector<SemanticBase> bases;
    std::vector<SemanticField> fields;
    bool is_polymorphic = false;
    bool is_abstract = false;
    bool is_template_primary = false;
    SourceLocation source;
};

struct SemanticOwner {
    SemanticFuncId function{};
    InteractionKind interaction = InteractionKind::PARAM;
    uint32_t index = 0;   // parameter index; ignored for return values
    OwnershipKind ownership = OwnershipKind::UNSPECIFIED;
    LifetimeKind lifetime = LifetimeKind::UNKNOWN;
    Mutability mutability = Mutability::IMMUTABLE;
    SemanticFuncId release{};   // semantic release entry, zero when absent
    std::string invalidation;   // source/contract note
};

// One method of an automatically exposed type. `abi_signature` is the direct
// link to the generated thunk; the backend never has to parse the thunk name to
// recover the method contract.
struct ExposedMethod {
    std::string name;
    std::string symbol;
    Hash128 abi_signature{};
};

// An `[[bring]]` capability contract: an opaque handle with a constructor /
// destructor policy and a list of callable thunks. It is recorded by the
// frontend and lowered into `ir::LoweredExposedType` for backend projections.
struct ExposedType {
    SemanticTypeId type{};
    Hash128 abi_type{};   // direct ABI TypeID link
    std::string qualified;
    std::string symbol;
    Hash128 create{};    // ABI create thunk signature, zero when absent
    Hash128 destroy{};   // ABI destroy thunk signature, zero when absent
    bool has_constructor = false;
    bool opaque = true;
    std::vector<ExposedMethod> methods;
};

// Rust-specific semantic facts. These are language extensions, not ABI facts:
// generics, trait declarations/impls, error enums, lifetimes, trait objects and
// async functions. The ABI mapping remains a separate lowering decision.
struct RustGenericParam {
    uint32_t index = 0;
    std::string name;
    std::string kind;   // type | const | lifetime
    std::string default_value;
};

struct RustGeneric {
    std::string id;
    std::string name;
    std::string path;
    std::string kind;   // type | function | trait | item
    std::vector<RustGenericParam> params;
    std::vector<std::string> where_clause;
    std::vector<std::string> instances;
};

struct RustTraitParameter {
    std::string name;
    std::string type;
};

struct RustTraitMethod {
    std::string name;
    std::string path;
    std::string abi;
    std::string return_type;
    bool has_receiver = false;
    bool required = false;
    std::vector<RustTraitParameter> params;
};

struct RustAssociatedType {
    std::string name;
    std::string kind;    // type | const
    std::string value;   // concrete type/value for an impl; empty on a trait
    std::vector<std::string> bounds;
};

struct RustTrait {
    std::string id;
    std::string name;
    std::string path;
    std::string kind;   // trait | impl
    std::string self_type;
    std::string trait_ref;
    bool negative = false;
    std::vector<RustGenericParam> params;
    std::vector<std::string> where_clause;
    std::vector<std::string> supertraits;
    std::vector<RustAssociatedType> associated_types;
    std::vector<RustTraitMethod> methods;
};

struct RustErrorVar {
    std::string name;
    std::string discriminant;
    std::string payload;
};

struct RustError {
    std::string id;
    std::string name;
    std::string path;
    std::string kind;   // enum | record | primitive
    std::vector<RustErrorVar> variants;
    std::vector<std::string> functions;
};

struct RustLifetime {
    std::string owner;
    std::string name;
    std::string kind;   // param | late_bound | outlives
    std::vector<std::string> bounds;
};

struct RustTraitObj {
    std::string owner;
    std::string context;   // parameter | return | field | alias
    std::string type;
    std::vector<std::string> traits;
};

struct RustAsyncFunc {
    std::string id;
    std::string path;
    std::string name;
    std::string return_type;
};

// Standard containers that need an explicit ABI contract. The language fact
// records where the container appears; it does not decide its layout.
struct RustContainer {
    std::string owner;
    std::string context;   // parameter | return | field | alias
    std::string type;
    std::string container;   // option | box | string | vec
    std::string element;
};

struct RustCargoDependency {
    std::string name;
    std::string requirement;
    std::string kind;
    std::string path;
    bool optional = false;
};

struct RustCargo {
    std::string package_id;
    std::string manifest_path;
    std::string workspace_root;
    std::string target_directory;
    std::vector<std::string> workspace_members;
    std::vector<std::string> default_members;
    std::vector<RustCargoDependency> dependencies;
};

struct RustSemantic {
    RustCargo cargo;
    std::vector<RustGeneric> generics;
    std::vector<RustTrait> traits;
    std::vector<RustError> errors;
    std::vector<RustLifetime> lifetimes;
    std::vector<RustTraitObj> trait_objects;
    std::vector<RustAsyncFunc> async_functions;
    std::vector<RustContainer> containers;
};

struct SemanticModule {
    std::string package_name;
    std::string package_version;
    uint32_t rules_version = 1;
    std::vector<SemanticType> types;
    std::vector<SemanticRecord> records;
    std::vector<SemanticFunc> functions;
    std::vector<TemplateDecl> templates;
    std::vector<TemplateInst> instances;
    std::vector<SemanticOwner> ownership;
    std::vector<ExposedType> exposed;
    RustSemantic rust;
};

}   // namespace skl::amc::semantic

export namespace skl::amc::ir {

// ABI identities. A type is identified by its stable TypeID; a function by its
// ABI signature hash. These are deliberately separate from the semantic ids in
// `semantic::Model` — lowering links the two, it never replaces either.
using AbiTypeId = Hash128;
using AbiFunctionId = Hash128;

enum class LoweringStatus : uint32_t {
    LOWERED,    // a corresponding ABI entity exists
    OPAQUE,     // representable, but only as an OPAQUE handle
    REJECTED,   // no safe ABI mapping
};

enum class LoweringReason : uint32_t {
    OK = 0,
    MISSING_ABI_TYPE,
    MISSING_ABI_FUNCTION,
    AMBIGUOUS_ABI_FUNCTION,
    MISSING_SEMANTIC_RECORD,
    LAYOUT_UNVERIFIED,
    OWNERSHIP_UNRESOLVED,
    TEMPLATE_NOT_MATERIALIZED,
};

struct LoweredBase {
    semantic::SemanticTypeId semantic{};
    AbiTypeId abi{};
    uint32_t bit_offset = 0;
    bool is_virtual = false;
};

struct LoweredField {
    std::string name;
    AbiTypeId type{};
    uint32_t bit_offset = 0;
    uint32_t bit_width = 0;
};

struct LoweredType {
    semantic::SemanticTypeId semantic{};
    AbiTypeId abi{};
    uint32_t abi_index = UINT32_MAX;
    std::string name;
    LoweringStatus status = LoweringStatus::REJECTED;
    LoweringReason reason = LoweringReason::MISSING_ABI_TYPE;
    uint32_t size = 0;
    uint32_t align = 0;
    Hash128 layout_hash{};
    std::vector<LoweredBase> bases;
    std::vector<LoweredField> fields;
};

struct LoweredParameter {
    AbiTypeId type{};
    uint32_t flags = 0;
};

struct LoweredFunction {
    semantic::SemanticFuncId semantic{};
    AbiFunctionId abi{};
    uint32_t abi_index = UINT32_MAX;
    std::string name;
    LoweringStatus status = LoweringStatus::REJECTED;
    LoweringReason reason = LoweringReason::MISSING_ABI_FUNCTION;
    Hash128 signature{};
    AbiTypeId return_type{};
    std::vector<LoweredParameter> parameters;
};

struct LoweredOwnership {
    semantic::SemanticFuncId function{};
    AbiFunctionId abi{};
    semantic::InteractionKind interaction = semantic::InteractionKind::PARAM;
    uint32_t index = 0;
    semantic::OwnershipKind ownership = semantic::OwnershipKind::UNSPECIFIED;
    semantic::LifetimeKind lifetime = semantic::LifetimeKind::UNKNOWN;
    semantic::Mutability mutability = semantic::Mutability::IMMUTABLE;
    AbiFunctionId release{};
    bool matched_abi_contract = false;
};

struct LoweredExposedMethod {
    std::string name;
    std::string symbol;
    AbiFunctionId abi{};
};

// Lowered `[[bring]]` capability: the opaque handle type, its create/destroy
// entry points and the thunk methods a consumer language can wrap. The method
// list is explicit; a backend never recovers it from the thunk spelling.
struct LoweredExposedType {
    semantic::SemanticTypeId semantic{};
    AbiTypeId abi{};
    std::string name;
    std::string symbol;
    LoweringStatus status = LoweringStatus::REJECTED;
    LoweringReason reason = LoweringReason::MISSING_ABI_TYPE;
    AbiFunctionId create{};
    AbiFunctionId destroy{};
    bool has_constructor = false;
    bool opaque = true;
    std::vector<LoweredExposedMethod> methods;
};

struct LoweredTemplateInstance {
    semantic::TemplateInstId instance{};
    Hash128 result{};
    AbiTypeId abi_type{};
    AbiFunctionId abi_function{};
    LoweringStatus status = LoweringStatus::REJECTED;
    LoweringReason reason = LoweringReason::TEMPLATE_NOT_MATERIALIZED;
};

struct LoweringResult {
    std::vector<LoweredType> types;
    std::vector<LoweredFunction> functions;
    std::vector<LoweredOwnership> ownership;
    std::vector<LoweredExposedType> exposed;
    std::vector<LoweredTemplateInstance> templates;
    uint32_t rules_version = 1;

    [[nodiscard]] bool has_rejections() const {
        for (const auto &type : types)
            if (type.status == LoweringStatus::REJECTED) return true;
        for (const auto &function : functions)
            if (function.status == LoweringStatus::REJECTED) return true;
        for (const auto &exposed : exposed)
            if (exposed.status == LoweringStatus::REJECTED) return true;
        for (const auto &instance : templates)
            if (instance.status == LoweringStatus::REJECTED) return true;
        return false;
    }
};

}   // namespace skl::amc::ir

export namespace skl::amc::ir {

// A0 contract: the IR is the only data exchanged between a frontend, the pass
// pipeline and a backend. Until A2 merges the two views, it aggregates the
// existing ABI module and the semantic model so the boundary can be frozen
// without moving code.
inline constexpr uint32_t module_schema_version = 2;

struct ArtifactInfo {
    bool semantic_loaded = false;
    bool lowering_loaded = false;
};

struct Module {
    ABIModule abi;
    semantic::SemanticModule semantic;
    LoweringResult lowering;
    ArtifactInfo artifact;
    uint32_t schema_version = module_schema_version;
};

}   // namespace skl::amc::ir

export namespace skl::amc::ir {

// A2 artifact boundary: the IR is the in-memory model; `.abix`, `.semantic`
// and `.lowering` are independent persistence contracts next to the artifact.
struct ArtifactPaths {
    std::string abi;
    std::string semantic;
    std::string lowering;
};

ArtifactPaths artifact_paths(const std::string &abi_path);

// Loading policy for the optional sidecars. Backends that only consume the
// ABI and lowering views can skip `.semantic` entirely, which avoids parsing
// the largest sidecar on the generation path.
struct LoadOptions {
    bool semantic = true;
    bool lowering = true;
};

// Loads the ABI artifact and its optional semantic/lowering sidecars into one
// IR module. A missing sidecar is not an error; a present but malformed sidecar
// is. `options` selects which sidecars are read. This keeps artifact naming and
// consistency in one place instead of duplicating `<path>.semantic` /
// `<path>.lowering` in every backend.
bool load_artifact(const std::string &abi_path, Module &module, std::string &error, LoadOptions options = {});

}   // namespace skl::amc::ir

export namespace skl::amc::ir {

// Call-ABI classification is deliberately separate from `LayoutHash`. Layout
// equality says two objects have the same bytes; call-ABI equality says those
// bytes travel in the same registers/stack slots. The first classifiers cover
// x86-64 SysV and Windows x64, the two 64-bit ABIs AMC targets.
enum class CallAbiTarget : uint32_t {
    SysV_x86_64 = 0,
    Win64_x64 = 1,
};

enum class AbiClass : uint8_t {
    None = 0,
    Integer,
    Sse,
    X87,
    Vector,
    Memory,
};

enum class ScalarAbiClass : uint8_t {
    None = 0,
    Integer,
    Sse,
    X87,
};

struct CallAbiField {
    // Byte offset of the field, or of the first byte touched by a bitfield.
    uint32_t offset = 0;
    uint32_t type = UINT32_MAX;
    // Absolute bit offset from the start of the record and the number of bits
    // occupied. `bit_width == 0` means an ordinary, byte-aligned field.
    uint32_t bit_offset = 0;
    uint32_t bit_width = 0;
};

// A structural type shape consumed by the classifier. The table is intentionally
// independent of the artifact wire format: tests and future frontends can
// construct it directly, and `build_call_abi_types` adapts an ABIModule.
struct CallAbiType {
    uint32_t size = 0;
    uint32_t align = 1;
    ScalarAbiClass scalar = ScalarAbiClass::None;
    bool is_vector = false;
    bool is_opaque = false;
    bool is_polymorphic = false;
    // Array element type, or the underlying type of an alias.
    uint32_t element_type = UINT32_MAX;
    uint32_t array_count = 0;
    std::vector<CallAbiField> fields;
};

struct CallAbiTypeTable {
    std::vector<CallAbiType> types;
};

struct CallAbiOptions {
    bool has_this = false;
    bool variadic = false;
};

struct CallAbiValue {
    uint32_t type = UINT32_MAX;
    uint32_t size = 0;
    uint32_t align = 1;
    // The value travels in a caller-owned temporary and the argument/return
    // slot is a pointer to it.
    bool indirect = false;
    // The value is passed on the stack (SysV MEMORY/X87) or spilled by Win64.
    bool in_memory = false;
    bool x87 = false;
    std::vector<AbiClass> eightbytes;
    uint32_t gp_registers = 0;
    uint32_t sse_registers = 0;
    // First argument register index (RDI/RCX family or XMM family), or
    // UINT32_MAX when this value does not consume that register file.
    uint32_t gp_register_start = UINT32_MAX;
    uint32_t sse_register_start = UINT32_MAX;
    // Byte offset from the caller's pre-call stack pointer when the value is
    // passed on the stack; UINT32_MAX when it travels only in registers.
    // Win64 offsets start after the 32-byte shadow space.
    uint32_t stack_offset = UINT32_MAX;
};

struct CallAbiSignature {
    CallAbiTarget target = CallAbiTarget::SysV_x86_64;
    bool sret = false;
    bool has_this = false;
    bool variadic = false;
    // A value in the signature has no modeled call ABI (e.g. a polymorphic
    // by-value record). No CALL_ABI record is emitted for such functions.
    bool unsupported = false;
    uint32_t gp_registers = 0;
    uint32_t sse_registers = 0;
    uint32_t x87_registers = 0;
    // SysV variadic calls pass this in AL.
    uint32_t vector_register_count = 0;
    // A non-MEMORY argument was forced to the stack because the register file
    // was exhausted.
    bool register_exhausted = false;
    uint32_t stack_bytes = 0;
    // Required alignment of the caller's argument stack area. SysV stack slots
    // follow the argument's natural alignment (at least 16 at the call site);
    // Win64 uses 8-byte slots after the shadow space but the call site is still
    // 16-byte aligned.
    uint32_t stack_alignment = 16;
    // Win64 requires 32 bytes of caller-allocated shadow space for every call;
    // SysV has no equivalent. Kept separate from argument stack bytes.
    uint32_t shadow_space_bytes = 0;
    CallAbiValue result;
    std::vector<CallAbiValue> arguments;
};

// Build a structural type table from an artifact. Record fields, aliases and
// primitive kinds are preserved. An array must carry an explicit element TypeID
// (persisted through TYPE_ELEMENTS); a missing element identity makes the array
// unsupported instead of guessing from the source spelling.
CallAbiTypeTable build_call_abi_types(const ABIModule &module);

// Classify a call from type-table indices.
CallAbiSignature classify_call(const CallAbiTypeTable &table, CallAbiTarget target, uint32_t return_type,
    const std::vector<uint32_t> &parameters, const CallAbiOptions &options = {});

// Select the call-ABI target from the module's recorded platform. Only
// x86-64 SysV and Windows x64 are modeled; other targets return false.
bool call_abi_target_for_module(const ABIModule &module, CallAbiTarget &target);

// Per-function target. Explicit sysv64/win64 attributes override the module
// default; vectorcall/regcall are rejected until their register rules exist.
bool call_abi_target_for_function(const ABIModule &module, const Function &function, CallAbiTarget &target);

// Convenience adapter for an AMC function. A non-zero owner type is treated as
// an implicit `this` pointer; variadic must be supplied by the caller because
// the artifact currently does not carry that flag in `Function::flags`.
CallAbiSignature classify_function(
    const ABIModule &module, const Function &function, CallAbiTarget target, CallAbiOptions options = {});

// Populate `module.call_abi` with one digest per function. Safe to call on a
// projected module; it clears stale records first. Unsupported target or value
// shapes leave no record.
constexpr uint32_t call_abi_record_version = 2;

void recompute_call_abi(ABIModule &module);

// Find the stored digest for a full function identity, or nullptr.
const CallAbiRecord *find_call_abi(const ABIModule &module, Hash128 function_identity);

// Stable digest of the classified call shape (not the nominal function name).
// The encoding is versioned, big-endian and intended for metadata/verify; it is
// not part of `LayoutHash` or `signature_hash` yet.
Hash128 call_abi_hash(const CallAbiSignature &signature);

const char *call_abi_target_name(CallAbiTarget target);
const char *call_abi_class_name(AbiClass value);
const char *scalar_abi_class_name(ScalarAbiClass value);

}   // namespace skl::amc::ir

export namespace skl::amc {

// AI-P1: verify that a runtime implementation still matches its frozen ABI
// contract.
//
// `contract`    — the published/frozen `.abix` (what consumers compiled against)
// `implementation` — metadata regenerated from the current sources
//
// Two modules are consistent only when their type sets, layouts, field sets,
// function signatures and optional interaction contracts are identical.
// Additions are reported as drift too, because they widen the ABI surface and
// must be an explicit decision. Ownership and error-boundary differences are
// reported as contract drift without being folded into layout compatibility.
enum class ChangeKind {
    TYPE_ADDED,
    TYPE_REMOVED,
    LAYOUT_CHANGED,
    FIELD_ADDED,
    FIELD_REMOVED,
    FIELD_OFFSET_CHANGED,
    FIELD_TYPE_CHANGED,
    FUNCTION_ADDED,
    FUNCTION_REMOVED,
    FUNCTION_SIGNATURE_CHANGED,
    FUNCTION_SYMBOL_CHANGED,
    FUNCTION_PARAMETER_CHANGED,
    CALLING_CONVENTION_CHANGED,
    CALL_ABI_CHANGED,
    CALL_ABI_UNSUPPORTED,
    OWNERSHIP_CHANGED,
    ERROR_BOUNDARY_CHANGED,
    INTERFACE_CHANGED,
    // A type-level string encoding changed while the layout and call ABI did
    // not. This is binary-compatible but contract-breaking.
    TYPE_ENCODING_CHANGED,
    // The generated boundary-validation policy changed (none/boundary/debug).
    // It is a code-generation policy, not a machine-ABI fact.
    VALIDATION_CHANGED,
};

const char *change_kind_name(ChangeKind kind);

struct VerifyChange {
    ChangeKind kind = ChangeKind::TYPE_REMOVED;
    std::string type;     // owning type name (may be empty for free functions)
    std::string name;     // field / function name when applicable
    std::string detail;   // human-readable explanation
};

struct VerifyResult {
    std::string package;
    std::string contract_path;
    std::string implementation_path;
    bool consistent = true;
    // False when a change breaks machine compatibility (layout, call ABI,
    // symbol, ownership, ...). A pure `TYPE_ENCODING_CHANGED` leaves this true:
    // the bits can be exchanged, but the contract is different.
    bool binary_compatible = true;
    std::vector<VerifyChange> changes;
};

bool verify_modules(
    const ABIModule &contract, const ABIModule &implementation, VerifyResult &result, std::string &error);

std::string verify_result_to_text(const VerifyResult &result);
std::string verify_result_to_json(const VerifyResult &result);
std::string verify_report_to_text(const std::vector<VerifyResult> &results);
std::string verify_report_to_json(const std::vector<VerifyResult> &results, bool consistent);

}   // namespace skl::amc

export namespace skl::amc::ir {

// Stable IR-layer policy facade. Query and Pass consume this instead of
// depending on one another; the implementation remains in Core/Verify.
using CompatibilityResult = amc::VerifyResult;
using CompatibilityChange = amc::VerifyChange;

bool compare_contracts(
    const ABIModule &contract, const ABIModule &implementation, CompatibilityResult &result, std::string &error);

}   // namespace skl::amc::ir

export namespace skl::amc::ir {

// Serializes the lowered contract next to an artifact (`<artifact>.lowering`).
// Like the semantic sidecar it is an auxiliary file: the ABI artifact itself is
// unchanged, so a consumer that does not understand lowering keeps working.
bool write_lowering_json(const LoweringResult &result, const std::string &path, std::string &error);
bool read_lowering_json(const std::string &path, LoweringResult &result, std::string &error);

// Loads `<artifact>.lowering` when it exists. Returns true when the sidecar is
// absent (the caller then behaves as before M4), false only for a malformed or
// unreadable sidecar.
bool load_lowering_sidecar(const std::string &artifact_path, LoweringResult &result, std::string &error);

// Applies the lowered ownership/type/function contract to the ABI view a
// backend projects. This is intentionally the only place a backend turns
// lowering records into ABI ownership data: it never re-derives ownership from
// a function name. A lowered record that references an ABI identity absent from
// the artifact is a hard error: it means the sidecar and artifact came from
// different builds.
// Read-only consistency check: every lowered entity that claims to be lowered
// must resolve to a TypeID/signature in the artifact. This is shared by the
// Pass pipeline and the backend application path.
bool validate_lowering_references(const LoweringResult &result, const ABIModule &module, std::string &error);

bool apply_lowering_contracts(const LoweringResult &result, ABIModule &module, std::string &error);

}   // namespace skl::amc::ir

SKL_RFS_ENUM(skl::amc::ir::LoweringStatus)
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringStatus::LOWERED, "lowered")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringStatus::OPAQUE, "opaque")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringStatus::REJECTED, "rejected")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::ir::LoweringReason)
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::OK, "ok")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::MISSING_ABI_TYPE, "missing_abi_type")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::MISSING_ABI_FUNCTION, "missing_abi_function")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::AMBIGUOUS_ABI_FUNCTION, "ambiguous_abi_function")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::MISSING_SEMANTIC_RECORD, "missing_semantic_record")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::LAYOUT_UNVERIFIED, "layout_unverified")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::OWNERSHIP_UNRESOLVED, "ownership_unresolved")
SKL_RFS_ENUM_VALUE(skl::amc::ir::LoweringReason::TEMPLATE_NOT_MATERIALIZED, "template_not_materialized")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::ChangeKind)
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::TYPE_ADDED, "type_added")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::TYPE_REMOVED, "type_removed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::LAYOUT_CHANGED, "layout_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FIELD_ADDED, "field_added")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FIELD_REMOVED, "field_removed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FIELD_OFFSET_CHANGED, "field_offset_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FIELD_TYPE_CHANGED, "field_type_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FUNCTION_ADDED, "function_added")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FUNCTION_REMOVED, "function_removed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FUNCTION_SIGNATURE_CHANGED, "function_signature_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FUNCTION_SYMBOL_CHANGED, "function_symbol_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::FUNCTION_PARAMETER_CHANGED, "function_parameter_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::CALLING_CONVENTION_CHANGED, "calling_convention_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::CALL_ABI_CHANGED, "call_abi_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::CALL_ABI_UNSUPPORTED, "call_abi_unsupported")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::OWNERSHIP_CHANGED, "ownership_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::ERROR_BOUNDARY_CHANGED, "error_boundary_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::INTERFACE_CHANGED, "interface_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::TYPE_ENCODING_CHANGED, "type_encoding_changed")
SKL_RFS_ENUM_VALUE(skl::amc::ChangeKind::VALIDATION_CHANGED, "validation_changed")
SKL_RFS_ENUM()

export namespace skl::amc::ir {

// Stable IR-layer policy facade for source->target type mapping. The matching
// implementation remains in Core/Core; Pass/TypeMapping adds diagnostics.
bool build_type_mapping(const ABIModule &source, const ABIModule &target, ABIModule &report, std::string &error);

}   // namespace skl::amc::ir

export namespace skl::amc::semantic {

// Bump when the canonical key encoding changes in a way that should produce
// different identities for the same source entity.
inline constexpr uint32_t semantic_rules_version = 1;

// SemanticTypeId covers the source-level type, including cv-qualifiers and the
// value category. ABI lowering computes a separate AbiTypeId and never
// overwrites these facts.
SemanticTypeId semantic_type_identity(SemanticTypeKind kind, std::string_view canonical_name,
    const Qualifiers &qualifiers, ValueCategory category, SemanticTypeId canonical, SemanticTypeId element,
    TemplateInstId instance, uint32_t rules_version = semantic_rules_version);

// SemanticFunctionId answers "which source overload is this?" It deliberately
// excludes the return type (C++ does not use it for ordinary overloads) and
// includes cv/ref qualifiers and template arguments.
SemanticFuncId semantic_function_identity(SemanticFuncKind kind, SemanticTypeId owner,
    std::string_view unqualified_name, const std::vector<SemanticTypeId> &parameters, const Qualifiers &qualifiers,
    ValueCategory ref_qualifier, TemplateInstId instance, uint32_t rules_version = semantic_rules_version);

TemplateDeclId template_decl_identity(TemplateTypeKind kind, std::string_view qualified_name,
    const std::vector<TemplateParam> &parameters, Hash128 requires_hash,
    uint32_t rules_version = semantic_rules_version);

struct TemplateArgKey {
    TemplateArgKind kind = TemplateArgKind::TYPE;
    SemanticTypeId type{};
    int64_t value = 0;
    TemplateDeclId template_decl{};
    Hash128 canonical{};   // canonical key for packs / other arguments
};

TemplateInstId template_instance_identity(TemplateDeclId declaration, const std::vector<TemplateArgKey> &arguments,
    bool explicit_specialization, uint32_t rules_version = semantic_rules_version);

}   // namespace skl::amc::semantic

SKL_RFS_ENUM(skl::amc::semantic::DeclarationKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::NAMESPACE, "namespace")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::RECORD, "record")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::ENUM, "enumeration")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::FIELD, "field")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::FUNC, "function")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::METHOD, "method")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::CREATE, "constructor")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::DESTORY, "destructor")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::TEMPLATE, "template")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::CONCEPT, "concept")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::TYPEDEF, "typedef")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::DeclarationKind::VARIABLE, "variable")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::SemanticTypeKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::BUILTIN, "builtin")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::POINTER, "pointer")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::LVREF, "lvalue_reference")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::RVREF, "rvalue_reference")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::ARRAY, "array")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::RECORD, "record")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::ENUM, "enumeration")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::FUNC, "function")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::MEMPTR, "member_pointer")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::TEMPARAM, "template_parameter")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::TEMINST, "template_instance")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::DEPEND, "dependent")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticTypeKind::UNKNOWN, "unknown")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::TemplateTypeKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateTypeKind::FUNC, "function")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateTypeKind::CLASS, "class")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateTypeKind::ALIAS, "alias")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateTypeKind::VARIABLE, "variable")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::TemplateParamKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateParamKind::TYPE, "type")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateParamKind::NON, "non_type")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateParamKind::TEMPLATE, "template_template")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::TemplateArgKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateArgKind::TYPE, "type")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateArgKind::INTEGRAL, "integral")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateArgKind::TEMPLATE, "template")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateArgKind::PACK, "pack")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::TemplateArgKind::OTHER, "other")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::InstOrigin)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::InstOrigin::IMPLICIT_COMPILER, "implicit_compiler")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::InstOrigin::EXPLICIT_SOURCE, "explicit_source")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::InstOrigin::AMC_REQUESTED, "amc_requested")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::InstOrigin::CONFIG_REQUESTED, "config_requested")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::SemanticFuncKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticFuncKind::FREE, "free_function")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticFuncKind::MEMBER, "member_function")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticFuncKind::CREATE, "constructor")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticFuncKind::DESTORY, "destructor")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticFuncKind::OPETATOR, "operator")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::SemanticFuncKind::CONVERSION, "conversion")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::OwnershipKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::OwnershipKind::UNSPECIFIED, "unspecified")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::OwnershipKind::BORROWED, "borrowed")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::OwnershipKind::OWNED, "owned")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::OwnershipKind::SHARED, "shared")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::OwnershipKind::OPAQUE, "opaque")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::OwnershipKind::TRANSFERRED, "transferred")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::LifetimeKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::LifetimeKind::UNKNOWN, "unknown")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::LifetimeKind::STATIC, "static")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::LifetimeKind::CALLER, "caller")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::LifetimeKind::OWNER, "owner")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::LifetimeKind::SCOPE, "scope")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::Mutability)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::Mutability::IMMUTABLE, "immutable")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::Mutability::MUTABLE, "mutable")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::semantic::InteractionKind)
SKL_RFS_ENUM_VALUE(skl::amc::semantic::InteractionKind::PARAM, "parameter")
SKL_RFS_ENUM_VALUE(skl::amc::semantic::InteractionKind::RETURN, "return_value")
SKL_RFS_ENUM()

export namespace skl::amc::semantic {

// Writes the semantic sidecar (`<artifact>.semantic`) as JSON. The sidecar is
// not part of the stable ABI artifact: it carries template declarations,
// instances and source-level facts for tools, diagnostics and lowering.
bool write_semantic_json(const SemanticModule &module, const std::string &path, std::string &error);

// Reads a semantic sidecar written by `write_semantic_json`. Unknown fields are
// ignored; a missing required field is reported instead of silently producing a
// partially linked model.
bool read_semantic_json(const std::string &path, SemanticModule &module, std::string &error);

}   // namespace skl::amc::semantic

export namespace skl::amc::semantic {

// Complete the semantic model from the ABI view.
//
// A frontend records source-level facts where it can (templates, constraints,
// overloads), but every ABI type and function still needs a semantic
// counterpart so lowering has a direct link instead of re-deriving one from a
// name. This pass creates the missing SemanticType/SemanticRecord/
// SemanticFunction records and fills `SemanticType::abi_type` /
// `SemanticFunction::abi_signature`. Existing records are never replaced, so
// frontend source facts keep precedence over the synthesized fallback.
void synchronize_from_abi(const ABIModule &module, SemanticModule &semantic);

}   // namespace skl::amc::semantic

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
#include <llvm/DebugInfo/CodeView/CVTypeVisitor.h>
#include <llvm/DebugInfo/CodeView/LazyRandomTypeCollection.h>
#include <llvm/DebugInfo/CodeView/SymbolDeserializer.h>
#include <llvm/DebugInfo/CodeView/SymbolRecord.h>
#include <llvm/DebugInfo/CodeView/TypeDeserializer.h>
#include <llvm/DebugInfo/CodeView/TypeIndex.h>
#include <llvm/DebugInfo/CodeView/TypeRecord.h>
#include <llvm/DebugInfo/DWARF/DWARFContext.h>
#include <llvm/DebugInfo/PDB/IPDBSession.h>
#include <llvm/DebugInfo/PDB/Native/GlobalsStream.h>
#include <llvm/DebugInfo/PDB/Native/NativeSession.h>
#include <llvm/DebugInfo/PDB/Native/PDBFile.h>
#include <llvm/DebugInfo/PDB/Native/PublicsStream.h>
#include <llvm/DebugInfo/PDB/Native/SymbolStream.h>
#include <llvm/DebugInfo/PDB/Native/TpiStream.h>
#include <llvm/DebugInfo/PDB/PDB.h>
#include <llvm/DebugInfo/PDB/PDBSymbolExe.h>
#include <llvm/Demangle/Demangle.h>
#include <llvm/Object/Archive.h>
#include <llvm/Object/Binary.h>
#include <llvm/Object/COFF.h>
// LLVM <= 22 keeps COFFObjectFile in its own header; LLVM 23 folded it into
// COFF.h.
#if __has_include(<llvm/Object/COFFObjectFile.h>)
#  include <llvm/Object/COFFObjectFile.h>
#endif
#include <llvm/Object/ELFObjectFile.h>
#include <llvm/Object/ObjectFile.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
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

struct Hash128Hash {
    std::size_t operator()(Hash128 value) const noexcept {
        return static_cast<std::size_t>(value.lo ^ (value.hi * 0x9e3779b97f4a7c15ULL));
    }
};

std::string short_name(std::string_view name) {
    const std::size_t separator = name.rfind("::");
    return std::string(separator == std::string_view::npos ? name : name.substr(separator + 2));
}

// A field is only comparable when both sides use a real identifier. Synthetic
// names (`<anonymous>`, compiler-generated members) cannot be matched against a
// DWARF `DW_AT_name`.
bool is_layout_field_name(std::string_view name) {
    if (name.empty()) return false;
    for (const char character : name) {
        const auto value = static_cast<unsigned char>(character);
        if (!(std::isalnum(value) != 0 || character == '_')) return false;
    }
    return true;
}

// The `:dwarf` / `:pdb` suffix on a layout origin names the debug source that
// produced the definition. It is what the report labels the observed size with.
std::string_view origin_source(const std::string &origin) {
    const std::size_t separator = origin.rfind(':');
    return separator == std::string::npos ? std::string_view("debug") : std::string_view(origin).substr(separator + 1);
}

std::string dwarf_full_name(const llvm::DWARFDie &die) {
    std::string name;
    llvm::raw_string_ostream stream(name);
    die.getFullName(stream);
    stream.flush();
    return name;
}

std::optional<uint64_t> dwarf_unsigned(const llvm::DWARFDie &die, llvm::dwarf::Attribute attribute) {
    const auto value = die.find(attribute);
    if (!value) return std::nullopt;
    return value->getAsUnsignedConstant();
}

// Follows a `DW_AT_type` reference and returns the byte size the debug info
// records for it. Pointer types may omit `DW_AT_byte_size`; `getTypeSize`
// falls back to the unit's address size in that case.
std::optional<uint64_t> dwarf_type_size(llvm::DWARFDie die, uint64_t pointer_size) {
    llvm::DWARFDie type = die.resolveReferencedType(llvm::dwarf::DW_AT_type);
    if (type) {
        if (const auto value = dwarf_unsigned(type, llvm::dwarf::DW_AT_byte_size)) return value;
        if (const auto value = type.getTypeSize(pointer_size)) return value;
    }
    if (const auto value = dwarf_unsigned(die, llvm::dwarf::DW_AT_byte_size)) return value;
    return die.getTypeSize(pointer_size);
}

void collect_dwarf_members(llvm::DWARFDie die, uint64_t pointer_size, std::vector<LayoutField> &fields) {
    for (llvm::DWARFDie child : die) {
        if (child.getTag() != llvm::dwarf::DW_TAG_member) continue;
        // A declaration describes the header, not storage in this binary.
        if (child.find(llvm::dwarf::DW_AT_declaration)) continue;
        // Compiler-generated members (vptr, padding) have no ABI name to match.
        if (child.find(llvm::dwarf::DW_AT_artificial)) continue;
        const char *name = child.getShortName();
        if (name == nullptr || *name == '\0') continue;
        LayoutField field;
        field.name = name;
        const auto bit_size = dwarf_unsigned(child, llvm::dwarf::DW_AT_bit_size);
        if (bit_size) {
            field.bit_size = *bit_size;
            if (const auto bit_offset = dwarf_unsigned(child, llvm::dwarf::DW_AT_data_bit_offset)) {
                field.bit_offset = *bit_offset;
                field.has_bit_offset = true;
                field.byte_offset = field.bit_offset / 8;
                field.has_byte_offset = true;
            }
            // DWARF 4 records `DW_AT_bit_offset` from the storage unit's most
            // significant bit. Without the unit's endianness and storage width
            // the absolute offset is ambiguous, so only the width is compared.
        } else {
            const auto offset = dwarf_unsigned(child, llvm::dwarf::DW_AT_data_member_location);
            if (!offset) continue;   // static member or an unmodelled location expression
            field.byte_offset = *offset;
            field.has_byte_offset = true;
        }
        if (const auto size = dwarf_type_size(child, pointer_size)) field.byte_size = *size;
        fields.push_back(std::move(field));
    }
}

void collect_dwarf_layouts(
    const llvm::object::ObjectFile &object, const std::string &path, std::vector<LayoutType> &layouts) {
    auto context = llvm::DWARFContext::create(
        object, llvm::DWARFContext::ProcessDebugRelocations::Process,
        /*LoadedObjectInfo=*/nullptr, /*DWPName=*/{}, [](llvm::Error error) { llvm::consumeError(std::move(error)); },
        [](llvm::Error error) { llvm::consumeError(std::move(error)); });
    if (!context) return;
    const std::string origin = path + ":dwarf";
    std::unordered_map<std::string, std::size_t> index;
    for (const std::unique_ptr<llvm::DWARFUnit> &unit_holder : context->compile_units()) {
        llvm::DWARFUnit *unit = unit_holder.get();
        if (unit == nullptr) continue;
        const uint64_t pointer_size = unit->getAddressByteSize();
        for (const llvm::DWARFDebugInfoEntry &entry : unit->dies()) {
            const llvm::DWARFDie die(unit, &entry);
            const auto tag = die.getTag();
            const bool record = tag == llvm::dwarf::DW_TAG_structure_type
                             || tag == llvm::dwarf::DW_TAG_class_type
                             || tag == llvm::dwarf::DW_TAG_union_type;
            const bool alias = tag == llvm::dwarf::DW_TAG_typedef;
            const bool enumeration = tag == llvm::dwarf::DW_TAG_enumeration_type;
            if (!record && !alias && !enumeration) continue;
            if (die.find(llvm::dwarf::DW_AT_declaration)) continue;
            LayoutType layout;
            layout.name = dwarf_full_name(die);
            if (layout.name.empty()) continue;
            layout.origin = origin;
            if (const auto size = dwarf_type_size(die, pointer_size)) {
                layout.size = *size;
                layout.has_size = true;
            }
            if (const auto align = dwarf_unsigned(die, llvm::dwarf::DW_AT_alignment)) {
                layout.align = *align;
                layout.has_align = true;
            }
            if (record) collect_dwarf_members(die, pointer_size, layout.fields);
            // Multiple CUs can describe the same definition. Keep one entry per
            // (origin, name), preferring the copy that carries the field list.
            const std::string key = origin + '\0' + layout.name;
            const auto found = index.find(key);
            if (found == index.end()) {
                index.emplace(key, layouts.size());
                layouts.push_back(std::move(layout));
                continue;
            }
            LayoutType &existing = layouts[found->second];
            if (!existing.has_size && layout.has_size) {
                existing.size = layout.size;
                existing.has_size = true;
            }
            if (!existing.has_align && layout.has_align) {
                existing.align = layout.align;
                existing.has_align = true;
            }
            if (existing.fields.empty() && !layout.fields.empty()) existing.fields = std::move(layout.fields);
        }
    }
}

// ---------------------------------------------------------------------------
// PDB (CodeView) reader
//
// LLVM's native PDB reader is the Windows counterpart of DWARFContext: the
// public symbol stream is the linker-visible function surface, and the TPI
// stream is where CodeView stores record/union/enum layouts. The IPDB symbol
// abstraction does not expose UDT members, so the layout walk reads the type
// records directly.
// ---------------------------------------------------------------------------

bool is_coff_object(const ObjectFile &object) { return llvm::isa<llvm::object::COFFObjectFile>(&object); }

bool load_pdb_session(const std::string &binary_path, const SurfaceCoverageOptions &options, const ObjectFile &object,
    std::unique_ptr<llvm::pdb::IPDBSession> &session, std::string &error) {
    error.clear();
    if (!is_coff_object(object)) {
        if (!options.pdb_path.empty()) {
            error = binary_path + ": --pdb-path applies to PE/COFF binaries";
            return false;
        }
        return true;
    }
    if (!options.pdb_path.empty()) {
        if (auto failure = llvm::pdb::loadDataForPDB(llvm::pdb::PDB_ReaderType::Native, options.pdb_path, session)) {
            error = options.pdb_path + ": " + llvm::toString(std::move(failure));
            return false;
        }
        return true;
    }
    // Locate the PDB recorded in the image's CodeView debug directory. A
    // missing PDB is missing debug info, not an I/O error: the layout report
    // distinguishes "unverified" from "compatible", and an explicit
    // `--pdb-path` above is the only case where a load failure is fatal.
    if (auto failure = llvm::pdb::loadDataForEXE(llvm::pdb::PDB_ReaderType::Native, binary_path, session)) {
        llvm::consumeError(std::move(failure));
        session.reset();
    }
    return true;
}

// Size of a CodeView type. Members are compared through their field width, so
// an unknown size simply leaves the width check out instead of inventing one.
std::optional<uint64_t> pdb_type_size(llvm::codeview::LazyRandomTypeCollection &types, llvm::codeview::TypeIndex index,
    uint64_t pointer_size, unsigned depth) {
    using llvm::codeview::SimpleTypeKind;
    using llvm::codeview::SimpleTypeMode;
    if (index.isNoneType()) return std::nullopt;
    if (index.isSimple()) {
        // Any non-direct simple type is a pointer (near/far/huge).
        if (index.getSimpleMode() != SimpleTypeMode::Direct) return pointer_size;
        switch (index.getSimpleKind()) {
            case SimpleTypeKind::None:
            case SimpleTypeKind::Void:
            case SimpleTypeKind::NotTranslated:             return std::nullopt;
            case SimpleTypeKind::HResult:
            case SimpleTypeKind::Int32:
            case SimpleTypeKind::UInt32:
            case SimpleTypeKind::Int32Long:
            case SimpleTypeKind::UInt32Long:
            case SimpleTypeKind::Float32:
            case SimpleTypeKind::Float32PartialPrecision:
            case SimpleTypeKind::Complex32:
            case SimpleTypeKind::Complex32PartialPrecision:
            case SimpleTypeKind::Boolean32:
            case SimpleTypeKind::Character32:               return 4;
            case SimpleTypeKind::SignedCharacter:
            case SimpleTypeKind::UnsignedCharacter:
            case SimpleTypeKind::NarrowCharacter:
            case SimpleTypeKind::Character8:
            case SimpleTypeKind::SByte:
            case SimpleTypeKind::Byte:
            case SimpleTypeKind::Boolean8:                  return 1;
            case SimpleTypeKind::WideCharacter:
            case SimpleTypeKind::Character16:
            case SimpleTypeKind::Int16Short:
            case SimpleTypeKind::UInt16Short:
            case SimpleTypeKind::Int16:
            case SimpleTypeKind::UInt16:
            case SimpleTypeKind::Float16:
            case SimpleTypeKind::Complex16:
            case SimpleTypeKind::Boolean16:                 return 2;
            case SimpleTypeKind::Float48:
            case SimpleTypeKind::Complex48:                 return 6;
            case SimpleTypeKind::Int64Quad:
            case SimpleTypeKind::UInt64Quad:
            case SimpleTypeKind::Int64:
            case SimpleTypeKind::UInt64:
            case SimpleTypeKind::Float64:
            case SimpleTypeKind::Complex64:
            case SimpleTypeKind::Boolean64:                 return 8;
            case SimpleTypeKind::Float80:
            case SimpleTypeKind::Complex80:                 return 10;
            case SimpleTypeKind::Int128Oct:
            case SimpleTypeKind::UInt128Oct:
            case SimpleTypeKind::Int128:
            case SimpleTypeKind::UInt128:
            case SimpleTypeKind::Float128:
            case SimpleTypeKind::Complex128:
            case SimpleTypeKind::Boolean128:                return 16;
        }
        return std::nullopt;
    }
    if (depth >= 16) return std::nullopt;   // malformed/cyclic debug info
    auto record = types.tryGetType(index);
    if (!record) return std::nullopt;
    switch (record->kind()) {
        case llvm::codeview::TypeLeafKind::LF_POINTER: {
            llvm::codeview::PointerRecord value;
            if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                llvm::consumeError(std::move(failure));
                return pointer_size;
            }
            return value.getSize() != 0 ? std::optional<uint64_t>(value.getSize())
                                        : std::optional<uint64_t>(pointer_size);
        }
        case llvm::codeview::TypeLeafKind::LF_MODIFIER: {
            llvm::codeview::ModifierRecord value;
            if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                llvm::consumeError(std::move(failure));
                return std::nullopt;
            }
            return pdb_type_size(types, value.getModifiedType(), pointer_size, depth + 1);
        }
        case llvm::codeview::TypeLeafKind::LF_ARRAY: {
            llvm::codeview::ArrayRecord value;
            if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                llvm::consumeError(std::move(failure));
                return std::nullopt;
            }
            return value.getSize();
        }
        case llvm::codeview::TypeLeafKind::LF_CLASS:
        case llvm::codeview::TypeLeafKind::LF_STRUCTURE:
        case llvm::codeview::TypeLeafKind::LF_INTERFACE: {
            llvm::codeview::ClassRecord value;
            if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                llvm::consumeError(std::move(failure));
                return std::nullopt;
            }
            if (value.isForwardRef() || value.getSize() == 0) return std::nullopt;
            return value.getSize();
        }
        case llvm::codeview::TypeLeafKind::LF_UNION: {
            llvm::codeview::UnionRecord value;
            if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                llvm::consumeError(std::move(failure));
                return std::nullopt;
            }
            if (value.isForwardRef() || value.getSize() == 0) return std::nullopt;
            return value.getSize();
        }
        case llvm::codeview::TypeLeafKind::LF_ENUM: {
            llvm::codeview::EnumRecord value;
            if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                llvm::consumeError(std::move(failure));
                return std::nullopt;
            }
            return pdb_type_size(types, value.getUnderlyingType(), pointer_size, depth + 1);
        }
        case llvm::codeview::TypeLeafKind::LF_BITFIELD: {
            llvm::codeview::BitFieldRecord value;
            if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                llvm::consumeError(std::move(failure));
                return std::nullopt;
            }
            return pdb_type_size(types, value.getType(), pointer_size, depth + 1);
        }
        default: return std::nullopt;
    }
}

class PdbFieldCollector final : public llvm::codeview::TypeVisitorCallbacks {
public:
    PdbFieldCollector(
        llvm::codeview::LazyRandomTypeCollection &types, uint64_t pointer_size, std::vector<LayoutField> &fields)
        : _types(types)
        , _pointer_size(pointer_size)
        , _fields(fields) {}

    llvm::Error visitKnownMember(llvm::codeview::CVMemberRecord &, llvm::codeview::DataMemberRecord &member) override {
        const std::string name = member.getName().str();
        if (name.empty()) return llvm::Error::success();
        LayoutField field;
        field.name = name;
        const uint64_t byte_offset = member.getFieldOffset();
        field.byte_offset = byte_offset;
        field.has_byte_offset = true;
        llvm::codeview::TypeIndex type = member.getType();
        if (!type.isSimple()) {
            if (auto record = _types.tryGetType(type)) {
                if (record->kind() == llvm::codeview::TypeLeafKind::LF_BITFIELD) {
                    llvm::codeview::BitFieldRecord bits;
                    if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, bits)) return failure;
                    field.bit_size = bits.getBitSize();
                    // CodeView records the bit position relative to the
                    // storage unit the member offset points at; the artifact
                    // model stores the absolute bit offset.
                    field.bit_offset = byte_offset * 8 + bits.getBitOffset();
                    field.has_bit_offset = true;
                    type = bits.getType();
                }
            }
        }
        if (const auto size = pdb_type_size(_types, type, _pointer_size, 0)) field.byte_size = *size;
        _fields.push_back(std::move(field));
        return llvm::Error::success();
    }

private:
    llvm::codeview::LazyRandomTypeCollection &_types;
    uint64_t _pointer_size;
    std::vector<LayoutField> &_fields;
};

void collect_pdb_fields(llvm::codeview::LazyRandomTypeCollection &types, llvm::codeview::TypeIndex field_list,
    uint64_t pointer_size, std::vector<LayoutField> &fields) {
    if (field_list.isNoneType() || field_list.isSimple()) return;
    auto record = types.tryGetType(field_list);
    if (!record || record->kind() != llvm::codeview::TypeLeafKind::LF_FIELDLIST) return;
    PdbFieldCollector collector(types, pointer_size, fields);
    if (auto failure = llvm::codeview::visitMemberRecordStream(record->content(), collector))
        llvm::consumeError(std::move(failure));
}

void collect_pdb_layouts(llvm::pdb::IPDBSession &session, const std::string &path, std::vector<LayoutType> &layouts) {
    auto &native = static_cast<llvm::pdb::NativeSession &>(session);
    llvm::pdb::PDBFile &file = native.getPDBFile();
    auto tpi_or = file.getPDBTpiStream();
    if (!tpi_or) {
        llvm::consumeError(tpi_or.takeError());
        return;
    }
    llvm::codeview::LazyRandomTypeCollection &types = tpi_or->typeCollection();
    const auto global = native.getGlobalScope();
    const uint64_t pointer_size = global ? global->getPointerByteSize() : 8;
    const std::string origin = path + ":pdb";

    std::unordered_map<std::string, std::size_t> index;
    const auto keep = [&layouts, &index](LayoutType layout) {
        // Several type records can describe the same definition (forward
        // declarations, module-local copies). Keep one entry per name and
        // prefer the copy that carries the field list and size.
        const auto found = index.find(layout.name);
        if (found == index.end()) {
            index.emplace(layout.name, layouts.size());
            layouts.push_back(std::move(layout));
            return;
        }
        LayoutType &existing = layouts[found->second];
        if (!existing.has_size && layout.has_size) {
            existing.size = layout.size;
            existing.has_size = true;
        }
        if (existing.fields.empty() && !layout.fields.empty()) existing.fields = std::move(layout.fields);
    };

    for (auto current = types.getFirst(); current; current = types.getNext(*current)) {
        auto record = types.tryGetType(*current);
        if (!record) continue;
        switch (record->kind()) {
            case llvm::codeview::TypeLeafKind::LF_CLASS:
            case llvm::codeview::TypeLeafKind::LF_STRUCTURE:
            case llvm::codeview::TypeLeafKind::LF_INTERFACE: {
                llvm::codeview::ClassRecord value;
                if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                    llvm::consumeError(std::move(failure));
                    continue;
                }
                if (value.isForwardRef()) continue;
                LayoutType layout;
                layout.name = value.getName().str();
                if (layout.name.empty()) continue;
                layout.origin = origin;
                if (value.getSize() != 0) {
                    layout.size = value.getSize();
                    layout.has_size = true;
                }
                collect_pdb_fields(types, value.getFieldList(), pointer_size, layout.fields);
                keep(std::move(layout));
                break;
            }
            case llvm::codeview::TypeLeafKind::LF_UNION: {
                llvm::codeview::UnionRecord value;
                if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                    llvm::consumeError(std::move(failure));
                    continue;
                }
                if (value.isForwardRef()) continue;
                LayoutType layout;
                layout.name = value.getName().str();
                if (layout.name.empty()) continue;
                layout.origin = origin;
                if (value.getSize() != 0) {
                    layout.size = value.getSize();
                    layout.has_size = true;
                }
                collect_pdb_fields(types, value.getFieldList(), pointer_size, layout.fields);
                keep(std::move(layout));
                break;
            }
            case llvm::codeview::TypeLeafKind::LF_ENUM: {
                llvm::codeview::EnumRecord value;
                if (auto failure = llvm::codeview::TypeDeserializer::deserializeAs(*record, value)) {
                    llvm::consumeError(std::move(failure));
                    continue;
                }
                if (value.isForwardRef()) continue;
                LayoutType layout;
                layout.name = value.getName().str();
                if (layout.name.empty()) continue;
                layout.origin = origin;
                if (const auto size = pdb_type_size(types, value.getUnderlyingType(), pointer_size, 0)) {
                    layout.size = *size;
                    layout.has_size = true;
                }
                keep(std::move(layout));
                break;
            }
            default: break;
        }
    }

    // `typedef` is an S_UDT record in the globals stream, not a TPI type. Read
    // the underlying type index so the same size resolver covers simple types.
    auto globals_or = file.getPDBGlobalsStream();
    if (!globals_or) {
        llvm::consumeError(globals_or.takeError());
        return;
    }
    auto symbols_or = file.getPDBSymbolStream();
    if (!symbols_or) {
        llvm::consumeError(symbols_or.takeError());
        return;
    }
    for (const uint32_t offset : globals_or->getGlobalsTable()) {
        const llvm::codeview::CVSymbol record = symbols_or->readRecord(offset);
        if (record.kind() != llvm::codeview::SymbolKind::S_UDT) continue;
        auto symbol = llvm::codeview::SymbolDeserializer::deserializeAs<llvm::codeview::UDTSym>(record);
        if (!symbol) {
            llvm::consumeError(symbol.takeError());
            continue;
        }
        LayoutType layout;
        layout.name = symbol->Name.str();
        if (layout.name.empty()) continue;
        layout.origin = origin;
        if (const auto size = pdb_type_size(types, symbol->Type, pointer_size, 0)) {
            layout.size = *size;
            layout.has_size = true;
        }
        keep(std::move(layout));
    }
}

void compare_one_layout(const Type &type, const LayoutType &observed, const ABIModule &module,
    const std::unordered_map<Hash128, uint32_t, Hash128Hash> &size_by_id, LayoutComparison &comparison) {
    const std::string label(origin_source(observed.origin));
    if (observed.has_size && type.size != 0 && type.size != observed.size) {
        comparison.size_matches = false;
        comparison.issues.push_back(
            "size: artifact=" + std::to_string(type.size) + " " + label + "=" + std::to_string(observed.size));
    }
    if (observed.has_align && type.align != 0 && type.align != observed.align) {
        comparison.align_matches = false;
        comparison.issues.push_back(
            "align: artifact=" + std::to_string(type.align) + " " + label + "=" + std::to_string(observed.align));
    }
    // Aliases and enums carry no field list; opaque records intentionally hide
    // theirs. Size/alignment is the whole check for them.
    if (type.kind != TypeKind::RECORD) return;
    if ((type.flags & type_opaque) != 0 || type.field_count == 0 || observed.fields.empty()) return;

    std::map<std::string, const LayoutField *> observed_fields;
    for (const LayoutField &field : observed.fields)
        observed_fields.emplace(field.name, &field);

    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = module.fields[type.field_begin + i];
        if ((field.flags & field_base) != 0) continue;   // C++ base: debug info records it separately
        if (!is_layout_field_name(field.name)) continue;
        const auto found = observed_fields.find(field.name);
        if (found == observed_fields.end()) {
            comparison.issues.push_back("field " + field.name + ": not in " + label);
            continue;
        }
        const LayoutField &match = *found->second;
        observed_fields.erase(found);
        const uint32_t artifact_bit_size =
            (field.flags & field_bitfield) != 0 ? ((field.flags >> field_bit_width_shift) & 0xFF) : 0;
        if ((artifact_bit_size != 0) != (match.bit_size != 0)) {
            comparison.issues.push_back("field " + field.name + ": bit-field shape differs");
            continue;
        }
        if (artifact_bit_size != 0) {
            if (artifact_bit_size != match.bit_size) {
                comparison.issues.push_back("field "
                                            + field.name
                                            + ": bit width artifact="
                                            + std::to_string(artifact_bit_size)
                                            + " "
                                            + label
                                            + "="
                                            + std::to_string(match.bit_size));
            }
            const uint64_t artifact_bit_offset =
                static_cast<uint64_t>(field.offset) * 8 + ((field.flags >> field_bit_offset_shift) & 0xFF);
            if (match.has_bit_offset && artifact_bit_offset != match.bit_offset) {
                comparison.issues.push_back("field "
                                            + field.name
                                            + ": bit offset artifact="
                                            + std::to_string(artifact_bit_offset)
                                            + " "
                                            + label
                                            + "="
                                            + std::to_string(match.bit_offset));
            }
            continue;
        }
        if (match.has_byte_offset && field.offset != match.byte_offset) {
            comparison.issues.push_back("field "
                                        + field.name
                                        + ": offset artifact="
                                        + std::to_string(field.offset)
                                        + " "
                                        + label
                                        + "="
                                        + std::to_string(match.byte_offset));
        }
        const auto size = size_by_id.find(field.type_id);
        if (size != size_by_id.end() && match.byte_size != 0 && size->second != match.byte_size) {
            comparison.issues.push_back("field "
                                        + field.name
                                        + ": width artifact="
                                        + std::to_string(size->second)
                                        + " "
                                        + label
                                        + "="
                                        + std::to_string(match.byte_size));
        }
    }
    for (const auto &entry : observed_fields)
        comparison.issues.push_back("field " + entry.first + ": not in artifact");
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

    void collect(const ObjectFile &object, llvm::pdb::IPDBSession *pdb) {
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
        if (pdb != nullptr) collect_pdb(*pdb);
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
        add_name(name_or->str(), _path, type);
    }

    // Shared tail of every evidence source: demangle, drop toolchain
    // plumbing, apply the include/ignore filters and record the item.
    void add_name(std::string raw, const std::string &origin, SymbolRef::Type type) {
        if (raw.empty() || starts_with_any(raw, boilerplate_raw)) return;
        const std::string demangled = llvm::demangle(raw);
        if (starts_with_any(demangled, boilerplate_raw)) return;
        if (is_operator_new_or_delete(demangled)) return;

        Classified classified = classify(demangled, type);
        if (classified.skip) return;
        if (!_options.include_std && is_std_name(classified.name)) return;
        if (ignored(_options, raw, demangled)) return;
        push(classified.kind, std::move(raw), std::move(classified.name), origin);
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
                // C has no linkage name; a -g C binary still records DW_AT_name.
                // Use it as the fallback so --dwarf also covers C libraries.
                const char *linkage = die.getLinkageName();
                if (linkage == nullptr || *linkage == '\0') {
                    // Some producers emit the DWARF 3/4 extension attribute
                    // directly instead of DW_AT_linkage_name.
                    if (const auto value = die.find(llvm::dwarf::DW_AT_MIPS_linkage_name)) {
                        auto text = value->getAsCString();
                        if (text) {
                            linkage = *text;
                        } else {
                            llvm::consumeError(text.takeError());
                        }
                    }
                }
                if (linkage == nullptr || *linkage == '\0') linkage = die.getShortName();
                if (linkage == nullptr || *linkage == '\0') continue;
                add_name(linkage, origin, SymbolRef::ST_Function);
            }
        }
    }

    // The PDB public symbol stream lists the linker-visible symbols. It is the
    // CodeView counterpart of `.dynsym` + linkage-named DIEs: functions that
    // are not exported from a DLL still appear here, so the command keeps the
    // same "what can the linker see" contract as `--dwarf`.
    void collect_pdb(llvm::pdb::IPDBSession &session) {
        auto &native = static_cast<llvm::pdb::NativeSession &>(session);
        llvm::pdb::PDBFile &file = native.getPDBFile();
        auto publics_or = file.getPDBPublicsStream();
        if (!publics_or) {
            llvm::consumeError(publics_or.takeError());
            return;
        }
        auto symbols_or = file.getPDBSymbolStream();
        if (!symbols_or) {
            llvm::consumeError(symbols_or.takeError());
            return;
        }
        const std::string origin = _path + ":pdb";
        for (const uint32_t offset : publics_or->getPublicsTable()) {
            const llvm::codeview::CVSymbol record = symbols_or->readRecord(offset);
            if (record.kind() != llvm::codeview::SymbolKind::S_PUB32) continue;
            auto symbol = llvm::codeview::SymbolDeserializer::deserializeAs<llvm::codeview::PublicSym32>(record);
            if (!symbol) {
                llvm::consumeError(symbol.takeError());
                continue;
            }
            if ((symbol->Flags & llvm::codeview::PublicSymFlags::Function) == llvm::codeview::PublicSymFlags::None)
                continue;
            add_name(symbol->Name.str(), origin, SymbolRef::ST_Function);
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
            collector.collect(*object, /*pdb=*/nullptr);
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

void write_layouts(std::string &output, const SurfaceCoverage &report, unsigned depth) {
    output += "{\n";
    indent(output, depth + 1);
    output += "\"declared\": " + std::to_string(report.declared_layouts) + ",\n";
    indent(output, depth + 1);
    output += "\"compared\": " + std::to_string(report.compared_layouts) + ",\n";
    indent(output, depth + 1);
    output += "\"matched\": " + std::to_string(report.matched_layouts) + ",\n";
    indent(output, depth + 1);
    output += "\"mismatched\": " + std::to_string(report.mismatched_layouts) + ",\n";
    indent(output, depth + 1);
    output += "\"missing\": " + std::to_string(report.missing_layouts) + ",\n";
    indent(output, depth + 1);
    output += "\"complete\": ";
    output += report.layouts_complete() ? "true" : "false";
    output += ",\n";
    indent(output, depth + 1);
    output += "\"consistent\": ";
    output += report.layouts_consistent() ? "true" : "false";
    output += ",\n";
    indent(output, depth + 1);
    output += "\"types\": [";
    if (report.layouts.empty()) {
        output += "]\n";
        indent(output, depth);
        output += "}";
        return;
    }
    output += "\n";
    for (std::size_t i = 0; i < report.layouts.size(); ++i) {
        const LayoutComparison &layout = report.layouts[i];
        indent(output, depth + 2);
        output += "{\"type\": ";
        json_string(output, layout.type);
        output += ", \"origin\": ";
        json_string(output, layout.origin);
        output += ", \"header\": {\"size\": "
                + std::to_string(layout.artifact_size)
                + ", \"align\": "
                + std::to_string(layout.artifact_align)
                + "}";
        // The key names the debug source that produced the definition, so a
        // DWARF report keeps its `dwarf` object and a PDB report gets `pdb`.
        output += ", \"";
        output += origin_source(layout.origin);
        output += "\": {\"size\": ";
        output += layout.has_observed_size ? std::to_string(layout.observed_size) : "null";
        output += ", \"align\": ";
        output += layout.has_observed_align ? std::to_string(layout.observed_align) : "null";
        output += "}, \"status\": ";
        output += layout.ok() ? "\"ok\"" : "\"mismatch\"";
        output += ", \"issues\": [";
        for (std::size_t j = 0; j < layout.issues.size(); ++j) {
            if (j != 0) output += ", ";
            json_string(output, layout.issues[j]);
        }
        output += "]}";
        output += i + 1 == report.layouts.size() ? "\n" : ",\n";
    }
    indent(output, depth + 1);
    output += "]\n";
    indent(output, depth);
    output += "}";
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
        std::unique_ptr<llvm::pdb::IPDBSession> pdb;
        if (options.use_pdb && !load_pdb_session(path, options, *object, pdb, error)) return false;
        SurfaceCollector collector(path, options, items);
        collector.collect(*object, pdb.get());
        return true;
    }
    if (auto *archive = llvm::dyn_cast<Archive>(binary)) return collect_archive(*archive, options, items, path, error);
    error = path + ": not an object file or archive";
    return false;
}

bool collect_binary_layouts(const std::string &path, const SurfaceCoverageOptions &options,
    std::vector<LayoutType> &layouts, std::string &error) {
    error.clear();
    auto binary_or = llvm::object::createBinary(path);
    if (!binary_or) {
        error = path + ": " + llvm::toString(binary_or.takeError());
        return false;
    }
    Binary *binary = binary_or->getBinary();
    if (auto *object = llvm::dyn_cast<ObjectFile>(binary)) {
        if (options.use_dwarf) collect_dwarf_layouts(*object, path, layouts);
        if (options.use_pdb) {
            std::unique_ptr<llvm::pdb::IPDBSession> pdb;
            if (!load_pdb_session(path, options, *object, pdb, error)) return false;
            if (pdb) collect_pdb_layouts(*pdb, path, layouts);
        }
        return true;
    }
    if (auto *archive = llvm::dyn_cast<Archive>(binary)) {
        llvm::Error children_error = llvm::Error::success();
        for (const Archive::Child &child : archive->children(children_error)) {
            auto child_binary = child.getAsBinary();
            if (!child_binary) {
                llvm::consumeError(child_binary.takeError());
                continue;
            }
            if (const auto *object = llvm::dyn_cast<ObjectFile>(child_binary->get())) {
                if (options.use_dwarf) collect_dwarf_layouts(*object, path, layouts);
            }
        }
        if (children_error) {
            error = "cannot read archive: " + llvm::toString(std::move(children_error));
            return false;
        }
        return true;
    }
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

bool compare_layouts(
    const ABIModule &module, const std::vector<LayoutType> &observed, SurfaceCoverage &report, std::string &error) {
    error.clear();
    report.layouts_used = true;

    std::unordered_map<Hash128, uint32_t, Hash128Hash> size_by_id;
    size_by_id.reserve(module.types.size() * 2 + 1);
    for (const Type &type : module.types)
        if (type.size != 0) size_by_id.emplace(type.id, type.size);

    std::unordered_map<std::string, std::vector<const LayoutType *>> by_name;
    std::unordered_map<std::string, std::vector<const LayoutType *>> by_short_name;
    for (const LayoutType &layout : observed) {
        by_name[layout.name].push_back(&layout);
        by_short_name[short_name(layout.name)].push_back(&layout);
    }

    // `module.sources` records the types the source actually declared. Use it
    // to keep synthesized support types out of the layout report; an artifact
    // without provenance falls back to every record/alias/enum.
    std::unordered_set<Hash128, Hash128Hash> sourced_types;
    for (const SourceOrigin &origin : module.sources)
        sourced_types.insert(origin.type_id);
    const bool have_sources = !module.sources.empty();

    for (const Type &type : module.types) {
        if (type.kind != TypeKind::RECORD && type.kind != TypeKind::ALIAS && type.kind != TypeKind::ENUM) continue;
        if (have_sources && sourced_types.count(type.id) == 0) continue;
        ++report.declared_layouts;
        std::vector<const LayoutType *> matches;
        const auto exact = by_name.find(type.name);
        if (exact != by_name.end()) {
            matches = exact->second;
        } else {
            // A C++ type may be declared with the full spelling while a C
            // consumer sees only the shortest name. Accept that only when it is
            // unambiguous, so two `Foo` types in different namespaces are never
            // silently paired with the wrong definition.
            const auto shallow = by_short_name.find(short_name(type.name));
            if (shallow != by_short_name.end() && shallow->second.size() == 1) matches = shallow->second;
        }
        if (matches.empty()) {
            ++report.missing_layouts;
            continue;
        }
        ++report.compared_layouts;
        bool all_ok = true;
        for (const LayoutType *match : matches) {
            LayoutComparison comparison;
            comparison.type = type.name;
            comparison.origin = match->origin;
            comparison.observed = true;
            comparison.artifact_size = type.size;
            comparison.artifact_align = type.align;
            comparison.observed_size = match->size;
            comparison.observed_align = match->align;
            comparison.has_observed_size = match->has_size;
            comparison.has_observed_align = match->has_align;
            compare_one_layout(type, *match, module, size_by_id, comparison);
            if (!comparison.ok()) all_ok = false;
            report.layouts.push_back(std::move(comparison));
        }
        if (all_ok) {
            ++report.matched_layouts;
        } else {
            ++report.mismatched_layouts;
        }
    }

    std::sort(report.layouts.begin(), report.layouts.end(), [](const LayoutComparison &a, const LayoutComparison &b) {
        return a.type == b.type ? a.origin < b.origin : a.type < b.type;
    });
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
            + " covered=";
    if (report.binary_types == 0) {
        output += "n/a";
        output += report.layouts_used ? " (see layouts)" : " (no vtable/typeinfo evidence)";
    } else {
        output += std::to_string(report.covered_types);
    }
    output += "\n";
    if (!report.undeclared_types.empty()) {
        output += "  undeclared types (vtable/typeinfo in binary, not in artifact):\n";
        for (const SurfaceItem &item : report.undeclared_types) {
            output += "    ";
            output += item.name;
            output += "\n";
        }
    }
    if (report.layouts_used) {
        output += "  layouts: declared="
                + std::to_string(report.declared_layouts)
                + " compared="
                + std::to_string(report.compared_layouts)
                + " matched="
                + std::to_string(report.matched_layouts)
                + " mismatched="
                + std::to_string(report.mismatched_layouts)
                + " missing-debug="
                + std::to_string(report.missing_layouts)
                + "\n";
        bool any = false;
        for (const LayoutComparison &layout : report.layouts) {
            if (!layout.observed) continue;
            any = true;
            const std::string label(origin_source(layout.origin));
            output += "    layout: " + layout.type;
            output += "  header=" + std::to_string(layout.artifact_size);
            output += " " + label + "=";
            output += layout.has_observed_size ? std::to_string(layout.observed_size) : "?";
            if (layout.has_observed_align) {
                output +=
                    " align=" + std::to_string(layout.artifact_align) + "/" + std::to_string(layout.observed_align);
            }
            output += layout.ok() ? "  OK\n" : "  MISMATCH\n";
            for (const std::string &issue : layout.issues) {
                output += "      ";
                output += issue;
                output += "\n";
            }
        }
        if (!any) output += "    (no debug type definitions observed; use a -g build or ship a PDB)\n";
    }
    switch (report.result()) {
        case CoverageStatus::COVERED:
            output += "  result: covered";
            if (report.layouts_used && !report.layouts_complete()) output += " (layouts unverified)";
            output += "\n";
            return;
        case CoverageStatus::NO_EVIDENCE:
            output += "  result: no-evidence\n";
            output += "  the binary exposes no functions; "
                    + std::to_string(report.declared_functions)
                    + " declared function(s) could not be checked (use --allow-empty to accept)\n";
            return;
        case CoverageStatus::DRIFT: break;
    }
    output += "  result: drift\n";
    output += "  "
            + std::to_string(report.undeclared_functions.size())
            + " undeclared function(s), "
            + std::to_string(report.undeclared_types.size())
            + " undeclared type(s)";
    if (report.layouts_used) output += ", " + std::to_string(report.mismatched_layouts) + " layout mismatch(es)";
    if (report.strict && !report.missing_functions.empty())
        output += ", " + std::to_string(report.missing_functions.size()) + " missing declared function(s)";
    if (report.strict && report.layouts_used && !report.layouts_complete())
        output += ", " + std::to_string(report.missing_layouts) + " unverified layout(s)";
    output += "\n";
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
    output += "\"pdb\": ";
    output += report.pdb_used ? "true" : "false";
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
    output += "\"available\": ";
    output += report.binary_types != 0 ? "true" : "false";
    output += ",\n";
    indent(output, 2);
    output += "\"undeclared\": ";
    write_items(output, report.undeclared_types, 2);
    output += "\n";
    indent(output, 1);
    output += "},\n";

    if (report.layouts_used) {
        indent(output, 1);
        output += "\"layouts\": ";
        write_layouts(output, report, 1);
        output += ",\n";
    }

    indent(output, 1);
    output += "\"result\": ";
    json_string(output, coverage_status_name(report.result()));
    output += ",\n";
    indent(output, 1);
    output += "\"no_evidence\": ";
    output += report.no_evidence() ? "true" : "false";
    output += ",\n";
    indent(output, 1);
    output += "\"consistent\": ";
    output += report.result() == CoverageStatus::COVERED ? "true" : "false";
    output += "\n}\n";
}

}   // namespace skl::amc::query

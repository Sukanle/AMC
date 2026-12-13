import skl.amc.lang;
import skl.amc.core;

#include <string>
#include <vector>
#include <set>
#include <algorithm>
#include <utility>
#include <cctype>
#include <cstdint>
#include "SKL/AMC/Private/Frontend/Cpp/Extractor.h"

#include <llvm/Support/Path.h>
#include <llvm/Support/raw_ostream.h>

namespace skl::amc::lang::frontend::cpp {

Extractor::Extractor(clang::ASTContext &c, const std::set<std::string> &wanted, amc::ABIModule &m,
    const std::vector<amc::lang::AdaptDecl> &a, std::vector<NativeAdapt> &out, amc::semantic::SemanticModule &s,
    std::vector<UnsupportedDecl> &u, std::string base)
    : ctx(c)
    , mangle(c.createMangleContext())
    , wanted(wanted)
    , module(m)
    , adapts(a)
    , adaptations(out)
    , semantic(s)
    , unsupported(u)
    , source_base(std::move(base)) {}

bool Extractor::VisitRecordDecl(clang::RecordDecl *d) {
    if (amc::lang::cancellation_requested()) return false;
    auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(d);
    if (!cxx || d->isImplicit() || !d->isThisDeclarationADefinition() || (!selected(d) && !has_selected_member(cxx)))
        return true;
    add_record(cxx);
    add_inherited_methods(cxx);
    return true;
}

bool Extractor::VisitEnumDecl(clang::EnumDecl *d) {
    if (amc::lang::cancellation_requested()) return false;
    if (d->isCompleteDefinition() && selected(d)) add_enum(d);
    return true;
}

bool Extractor::VisitTypedefNameDecl(clang::TypedefNameDecl *d) {
    if (amc::lang::cancellation_requested()) return false;
    if (selected(d)) add_alias(d);
    return true;
}

bool Extractor::VisitClassTemplateDecl(clang::ClassTemplateDecl *d) {
    if (amc::lang::cancellation_requested()) return false;
    if (d->isImplicit()) return true;
    if (!selected(d) && !has_selected_member(d->getTemplatedDecl())) return true;
    ensure_template_decl(d);
    for (clang::ClassTemplateSpecializationDecl *specialization : d->specializations()) {
        if (specialization->isCompleteDefinition())
            record_template_instance(d, specialization->getTemplateArgs().asArray(),
                specialization->getSpecializationKind(), specialization);
    }
    return true;
}

bool Extractor::VisitFunctionTemplateDecl(clang::FunctionTemplateDecl *d) {
    if (amc::lang::cancellation_requested()) return false;
    if (d->isImplicit()) return true;
    if (!selected(d)) return true;
    ensure_template_decl(d);
    for (clang::FunctionDecl *specialization : d->specializations()) {
        if (const clang::TemplateArgumentList *arguments = specialization->getTemplateSpecializationArgs())
            record_template_instance(
                d, arguments->asArray(), specialization->getTemplateSpecializationKind(), specialization);
    }
    return true;
}

bool Extractor::VisitClassTemplateSpecializationDecl(clang::ClassTemplateSpecializationDecl *d) {
    if (amc::lang::cancellation_requested()) return false;
    if (!d->isCompleteDefinition()) return true;
    clang::ClassTemplateDecl *declaration = d->getSpecializedTemplate();
    if (declaration == nullptr) return true;
    if (!selected(d) && !selected(declaration) && !has_selected_member(declaration->getTemplatedDecl())) return true;
    record_template_instance(declaration, d->getTemplateArgs().asArray(), d->getSpecializationKind(), d);
    return true;
}

bool Extractor::VisitFunctionDecl(clang::FunctionDecl *d) {
    if (amc::lang::cancellation_requested()) return false;
    const clang::FunctionTemplateSpecializationInfo *info = d->getTemplateSpecializationInfo();
    if (info != nullptr
        && info->TemplateArguments != nullptr
        && info->getTemplate() != nullptr
        && (selected(d) || selected(info->getTemplate()))) {
        record_template_instance(
            info->getTemplate(), info->TemplateArguments->asArray(), d->getTemplateSpecializationKind(), d);
    }
    return true;
}

bool Extractor::VisitDecl(clang::Decl *d) {
    if (amc::lang::cancellation_requested()) return false;
    if (auto *fn = llvm::dyn_cast<clang::FunctionDecl>(d))
        if (selected(fn)) add_function(fn);
    return true;
}

std::string Extractor::name(const clang::NamedDecl *d) const { return d->getQualifiedNameAsString(); }

std::string Extractor::symbol(const clang::FunctionDecl *d) const {
    if (d == nullptr || mangle == nullptr) return {};
    // A C-linkage declaration is exported under its source name; mangling it
    // would produce an internal C++ name that no provider exports.
    if (!mangle->shouldMangleDeclName(d)) return d->getNameAsString();
    // C++ overloads share a source name; the mangled name is the linker
    // identity the generated Rust/Zig externs must bind.
    std::string text;
    llvm::raw_string_ostream stream(text);
    if (const auto *ctor = llvm::dyn_cast<clang::CXXConstructorDecl>(d))
        mangle->mangleName(clang::GlobalDecl(ctor, clang::Ctor_Complete), stream);
    else if (const auto *dtor = llvm::dyn_cast<clang::CXXDestructorDecl>(d))
        mangle->mangleName(clang::GlobalDecl(dtor, clang::Dtor_Complete), stream);
    else
        mangle->mangleName(clang::GlobalDecl(d), stream);
    stream.flush();
    return text;
}

bool Extractor::plain_identifier(const std::string &s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

bool Extractor::projected_name(const std::string &s) {
    if (s.rfind("abix_", 0) == 0) return true;
    if (s.contains("std::")) return false;
    if (s.rfind("__gnu_cxx::", 0) == 0 || s.rfind("__cxxabiv1::", 0) == 0) return false;
    if (s.contains('<') || s.contains('&')) return false;
    return true;
}

void Extractor::report_unsupported(const clang::Decl *d, const std::string &declaration, const std::string &reason,
    amc::Hash128 type_id, bool is_record_layout) {
    if (!projected_name(declaration)) return;
    if (!unsupported_seen.insert(declaration).second) return;
    UnsupportedDecl entry;
    entry.declaration = declaration;
    entry.reason = reason;
    entry.type_id = type_id;
    entry.is_record_layout = is_record_layout;
    if (d != nullptr) {
        const auto presumed = ctx.getSourceManager().getPresumedLoc(d->getLocation());
        if (!presumed.isInvalid()) {
            entry.file = presumed.getFilename() != nullptr ? presumed.getFilename() : "";
            entry.line = presumed.getLine();
            entry.column = presumed.getColumn();
        }
    }
    unsupported.push_back(std::move(entry));
}

std::string Extractor::stable_source(const std::string &file) const {
    if (file.empty()) return file;
    const llvm::StringRef path(file);
    const llvm::StringRef base(source_base);
    if (path.size() > base.size() && path.starts_with(base) && llvm::sys::path::is_separator(path[base.size()])) {
        // Keep the path as declared relative to the configuration, so two
        // checkouts at different absolute paths produce the same artifact.
        return path.drop_front(base.size() + 1).str();
    }
    if (llvm::sys::path::is_absolute(path)) {
        // A header outside the configuration directory has no portable
        // relative spelling; the basename is deterministic and bounded.
        return llvm::sys::path::filename(path).str();
    }
    return file;
}

void Extractor::record_source(amc::Hash128 type_id, clang::SourceLocation location) {
    if (location.isInvalid()) return;
    const auto presumed = ctx.getSourceManager().getPresumedLoc(location);
    if (presumed.isInvalid()) return;
    amc::SourceOrigin origin;
    origin.type_id = type_id;
    origin.file = stable_source(presumed.getFilename() != nullptr ? presumed.getFilename() : "");
    origin.line = presumed.getLine();
    origin.column = presumed.getColumn();
    module.sources.push_back(std::move(origin));
}

amc::semantic::SourceLocation Extractor::semantic_source(clang::SourceLocation location) const {
    amc::semantic::SourceLocation out;
    if (location.isInvalid()) return out;
    const auto presumed = ctx.getSourceManager().getPresumedLoc(location);
    if (presumed.isInvalid()) return out;
    out.file = stable_source(presumed.getFilename() != nullptr ? presumed.getFilename() : "");
    out.line = presumed.getLine();
    out.column = presumed.getColumn();
    return out;
}

std::string Extractor::source_text(clang::SourceRange range) const {
    if (range.isInvalid()) return {};
    return clang::Lexer::getSourceText(
        clang::CharSourceRange::getTokenRange(range), ctx.getSourceManager(), ctx.getLangOpts())
        .str();
}

amc::Hash128 Extractor::source_hash(clang::SourceRange range, uint64_t domain) const {
    const std::string text = source_text(range);
    return text.empty() ? amc::Hash128{} : amc::hash_text(text, domain);
}

amc::semantic::SemanticTypeKind Extractor::semantic_type_kind(clang::QualType type) {
    if (type->isLValueReferenceType()) return amc::semantic::SemanticTypeKind::LVREF;
    if (type->isRValueReferenceType()) return amc::semantic::SemanticTypeKind::RVREF;
    if (type->isPointerType()) return amc::semantic::SemanticTypeKind::POINTER;
    if (type->isArrayType()) return amc::semantic::SemanticTypeKind::ARRAY;
    if (type->isFunctionType()) return amc::semantic::SemanticTypeKind::FUNC;
    if (type->isMemberPointerType()) return amc::semantic::SemanticTypeKind::MEMPTR;
    if (type->isRecordType()) return amc::semantic::SemanticTypeKind::RECORD;
    if (type->isEnumeralType()) return amc::semantic::SemanticTypeKind::ENUM;
    if (type->isBuiltinType()) return amc::semantic::SemanticTypeKind::BUILTIN;
    if (type->isDependentType()) return amc::semantic::SemanticTypeKind::DEPEND;
    return amc::semantic::SemanticTypeKind::UNKNOWN;
}

amc::semantic::SemanticTypeId Extractor::semantic_type_id(clang::QualType type) {
    const clang::QualType canonical = type.getCanonicalType();
    amc::semantic::Qualifiers qualifiers;
    qualifiers.is_const = type.isConstQualified();
    qualifiers.is_volatile = type.isVolatileQualified();
    qualifiers.is_restrict = type.isRestrictQualified();
    amc::semantic::ValueCategory category = amc::semantic::ValueCategory::VALUE;
    if (type->isLValueReferenceType())
        category = amc::semantic::ValueCategory::LVALUE;
    else if (type->isRValueReferenceType())
        category = amc::semantic::ValueCategory::XVALUE;
    const std::string spelling = canonical.getAsString();
    const std::string key = spelling
                          + (qualifiers.is_const ? "|c" : "")
                          + (qualifiers.is_volatile ? "|v" : "")
                          + (qualifiers.is_restrict ? "|r" : "")
                          + "|"
                          + std::to_string(static_cast<uint32_t>(category));
    const auto found = semantic_type_ids.find(key);
    if (found != semantic_type_ids.end()) return found->second;

    amc::semantic::SemanticTypeId element;
    if (type->isPointerType() || type->isReferenceType())
        element = semantic_type_id(type->getPointeeType());
    else if (const auto *array = ctx.getAsArrayType(type))
        element = semantic_type_id(array->getElementType());

    const amc::semantic::SemanticTypeKind kind = semantic_type_kind(type);
    const auto id = amc::semantic::semantic_type_identity(
        kind, spelling, qualifiers, category, {}, element, {}, amc::semantic::semantic_rules_version);
    semantic_type_ids.emplace(key, id);
    if (semantic_type_records.insert(id).second) {
        amc::semantic::SemanticType record;
        record.id = id;
        record.kind = kind;
        record.qualified = spelling;
        record.qualifiers = qualifiers;
        record.element = element;
        semantic.types.push_back(std::move(record));
    }
    return id;
}

amc::semantic::InstOrigin Extractor::instantiation_origin(clang::TemplateSpecializationKind kind) {
    switch (kind) {
        case clang::TSK_ExplicitSpecialization:
        case clang::TSK_ExplicitInstantiationDeclaration:
        case clang::TSK_ExplicitInstantiationDefinition:  return amc::semantic::InstOrigin::EXPLICIT_SOURCE;
        case clang::TSK_ImplicitInstantiation:            return amc::semantic::InstOrigin::IMPLICIT_COMPILER;
        default:                                          return amc::semantic::InstOrigin::IMPLICIT_COMPILER;
    }
}

void Extractor::append_argument_key(std::string &out, const amc::semantic::TemplateArg &argument) {
    out += std::to_string(static_cast<uint32_t>(argument.kind));
    out += ":";
    out += std::to_string(argument.type.value.lo);
    out += ":";
    out += std::to_string(argument.type.value.hi);
    out += ":";
    out += std::to_string(argument.value);
    out += ":";
    out += std::to_string(argument.template_decl.value.lo);
    out += ":";
    out += std::to_string(argument.template_decl.value.hi);
    out += ":";
    out += std::to_string(argument.canonical.lo);
    out += ":";
    out += std::to_string(argument.canonical.hi);
    out += ";";
}

amc::semantic::TemplateArg Extractor::convert_argument(const clang::TemplateArgument &argument) {
    amc::semantic::TemplateArg out;
    switch (argument.getKind()) {
        case clang::TemplateArgument::Type:
            out.kind = amc::semantic::TemplateArgKind::TYPE;
            out.type = semantic_type_id(argument.getAsType());
            break;
        case clang::TemplateArgument::Integral:
            out.kind = amc::semantic::TemplateArgKind::INTEGRAL;
            out.value = argument.getAsIntegral().getSExtValue();
            break;
        case clang::TemplateArgument::Template:
            out.kind = amc::semantic::TemplateArgKind::TEMPLATE;
            if (auto *decl = argument.getAsTemplate().getAsTemplateDecl())
                out.template_decl = ensure_template_decl(decl);
            break;
        case clang::TemplateArgument::TemplateExpansion:
            out.kind = amc::semantic::TemplateArgKind::PACK;
            if (auto *decl = argument.getAsTemplateOrTemplatePattern().getAsTemplateDecl())
                out.template_decl = ensure_template_decl(decl);
            break;
        case clang::TemplateArgument::Pack: {
            out.kind = amc::semantic::TemplateArgKind::PACK;
            std::string key;
            for (const auto &child : argument.pack_elements()) {
                const auto converted = convert_argument(child);
                append_argument_key(key, converted);
            }
            out.canonical = amc::hash_text(key, 0X5041434BULL);
            break;
        }
        default: out.kind = amc::semantic::TemplateArgKind::OTHER; break;
    }
    return out;
}

amc::semantic::TemplateDeclId Extractor::ensure_template_decl(clang::TemplateDecl *decl) {
    const auto found = semantic_templates.find(decl);
    if (found != semantic_templates.end()) return found->second;

    amc::semantic::TemplateDecl record;
    record.kind = llvm::isa<clang::ClassTemplateDecl>(decl) ? amc::semantic::TemplateTypeKind::CLASS
                                                            : amc::semantic::TemplateTypeKind::FUNC;
    record.qualified_name = decl->getQualifiedNameAsString();
    if (const clang::TemplateParameterList *parameters = decl->getTemplateParameters()) {
        if (const clang::Expr *require = parameters->getRequiresClause())
            record.requires_source = source_text(require->getSourceRange());
        if (!record.requires_source.empty())
            record.requires_hash = amc::hash_text(record.requires_source, 0X52455153ULL);
        for (unsigned i = 0; i < parameters->size(); ++i) {
            const clang::NamedDecl *parameter = parameters->getParam(i);
            amc::semantic::TemplateParam out;
            out.index = i;
            out.name = parameter->getNameAsString();
            if (auto *type = llvm::dyn_cast<clang::TemplateTypeParmDecl>(parameter)) {
                out.kind = amc::semantic::TemplateParamKind::TYPE;
                if (type->hasDefaultArgument())
                    out.default_argument = source_hash(type->getDefaultArgument().getSourceRange(), 0X44454641ULL);
                if (type->hasTypeConstraint()) {
                    if (const clang::TypeConstraint *constraint = type->getTypeConstraint()) {
                        if (const clang::Expr *expression = constraint->getImmediatelyDeclaredConstraint()) {
                            out.constraint = source_hash(expression->getSourceRange(), 0X434F4E53ULL);
                            out.constraint_source = source_text(expression->getSourceRange());
                        }
                    }
                }
            } else if (auto *non_type = llvm::dyn_cast<clang::NonTypeTemplateParmDecl>(parameter)) {
                out.kind = amc::semantic::TemplateParamKind::NON;
                if (non_type->hasDefaultArgument())
                    out.default_argument = source_hash(non_type->getDefaultArgument().getSourceRange(), 0X44454641ULL);
            } else if (auto *template_parameter = llvm::dyn_cast<clang::TemplateTemplateParmDecl>(parameter)) {
                out.kind = amc::semantic::TemplateParamKind::TEMPLATE;
                if (template_parameter->hasDefaultArgument())
                    out.default_argument =
                        source_hash(template_parameter->getDefaultArgument().getSourceRange(), 0X44454641ULL);
            } else {
                continue;
            }
            record.parameters.push_back(std::move(out));
        }
    }
    record.id = amc::semantic::template_decl_identity(record.kind, record.qualified_name, record.parameters,
        record.requires_hash, amc::semantic::semantic_rules_version);
    record.source = semantic_source(decl->getLocation());
    semantic.templates.push_back(record);
    semantic_templates.emplace(decl, record.id);
    return record.id;
}

void Extractor::record_template_instance(clang::TemplateDecl *decl, llvm::ArrayRef<clang::TemplateArgument> arguments,
    clang::TemplateSpecializationKind kind, clang::NamedDecl *instantiated) {
    if (decl == nullptr) return;
    const amc::semantic::TemplateDeclId declaration = ensure_template_decl(decl);
    std::vector<amc::semantic::TemplateArg> semantic_arguments;
    std::vector<amc::semantic::TemplateArgKey> keys;
    semantic_arguments.reserve(arguments.size());
    keys.reserve(arguments.size());
    for (const auto &argument : arguments) {
        auto converted = convert_argument(argument);
        amc::semantic::TemplateArgKey key;
        key.kind = converted.kind;
        key.type = converted.type;
        key.value = converted.value;
        key.template_decl = converted.template_decl;
        key.canonical = converted.canonical;
        keys.push_back(key);
        semantic_arguments.push_back(std::move(converted));
    }
    const bool explicit_specialization = kind == clang::TSK_ExplicitSpecialization;
    const auto instance = amc::semantic::template_instance_identity(
        declaration, keys, explicit_specialization, amc::semantic::semantic_rules_version);
    if (!semantic_instances.insert(instance).second) return;

    amc::semantic::TemplateInst record;
    record.id = instance;
    record.declaration = declaration;
    record.args = std::move(semantic_arguments);
    record.origin = instantiation_origin(kind);
    record.is_explicit_specialization = explicit_specialization;
    record.constraint.evaluated = false;
    record.constraint.satisfied = false;
    record.constraint.reason = "recorded from Clang; constraint satisfaction is enforced by the compiler";
    record.source = semantic_source(instantiated != nullptr ? instantiated->getLocation() : decl->getLocation());

    if (instantiated != nullptr) {
        if (auto *specialization = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(instantiated)) {
            record.result = amc::semantic::semantic_type_identity(amc::semantic::SemanticTypeKind::TEMINST,
                specialization->getQualifiedNameAsString(), {}, amc::semantic::ValueCategory::VALUE, {}, {}, instance,
                amc::semantic::semantic_rules_version)
                                .value;
        } else if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(instantiated)) {
            auto function_kind = amc::semantic::SemanticFuncKind::FREE;
            amc::semantic::SemanticTypeId owner;
            if (auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(function)) {
                if (llvm::isa<clang::CXXConstructorDecl>(method))
                    function_kind = amc::semantic::SemanticFuncKind::CREATE;
                else if (llvm::isa<clang::CXXDestructorDecl>(method))
                    function_kind = amc::semantic::SemanticFuncKind::DESTORY;
                else if (llvm::isa<clang::CXXConversionDecl>(method))
                    function_kind = amc::semantic::SemanticFuncKind::CONVERSION;
                else
                    function_kind = amc::semantic::SemanticFuncKind::MEMBER;
                owner = semantic_type_id(ctx.getCanonicalTagType(method->getParent()));
            }
            std::vector<amc::semantic::SemanticTypeId> parameters;
            parameters.reserve(function->getNumParams());
            for (const auto *parameter : function->parameters())
                parameters.push_back(semantic_type_id(parameter->getType()));
            record.result = amc::semantic::semantic_function_identity(function_kind, owner, function->getNameAsString(),
                parameters, {}, amc::semantic::ValueCategory::VALUE, instance, amc::semantic::semantic_rules_version)
                                .value;
        }
    }
    semantic.instances.push_back(std::move(record));
}

void Extractor::add_namespaces(const clang::NamedDecl *d) {
    const auto *context = d->getDeclContext();
    std::vector<std::string> names;
    while (context && !llvm::isa<clang::TranslationUnitDecl>(context)) {
        if (const auto *named = llvm::dyn_cast<clang::NamespaceDecl>(context)) {
            if (!named->isAnonymousNamespace()) names.push_back(named->getQualifiedNameAsString());
        }
        context = context->getParent();
    }
    // for (auto it = names.rbegin(); it != names.rend(); ++it) {
    for (auto &e : names) {
        if (ids.count(e)) continue;
        amc::Type t;
        t.name = e;
        t.kind = amc::TypeKind::NAMESPACE;
        amc::assign_type_identity(t);
        t.size = t.align = 1;
        ids.emplace(t.name, t.id);
        module.types.push_back(std::move(t));
    }
}

bool Extractor::selected(const clang::NamedDecl *d) const {
    auto n = name(d);
    return wanted.count(n) || wanted.count(d->getNameAsString());
}

bool Extractor::has_selected_member(const clang::CXXRecordDecl *d) const {
    const auto prefix = name(d) + "::";
    for (const auto &symbol : wanted)
        if (symbol.starts_with(prefix)) return true;
    return false;
}

amc::Hash128 Extractor::add_type(clang::QualType qt) {
    // Keep the source spelling before canonicalizing: a typedef such as
    // `abix_span_i32` names a concrete instantiation, and that name should
    // be the exported ABI entity even when the alias is not an explicit
    // export symbol.
    const std::string original = qt.getAsString();
    // A typedef declared inside a class is a member typedef (for example
    // `std::allocator<T>::allocator_type`). Its unqualified spelling must
    // never become a global ABI type name, or generated code would emit
    // `TypeTraits<::allocator_type>`, which is not valid at namespace scope.
    // `getAs` looks through sugar (elaborated/qualified spellings), so this
    // finds the typedef even when it is written as a member type.
    bool member_typedef = false;
    if (const auto *typedef_type = qt->getAs<clang::TypedefType>())
        member_typedef = llvm::isa<clang::CXXRecordDecl>(typedef_type->getDecl()->getDeclContext());
    qt = qt.getCanonicalType();
    auto s = qt.getAsString();
    auto it = ids.find(s);
    if (it != ids.end()) return it->second;
    if (original != s) {
        auto alias = ids.find(original);
        if (alias != ids.end()) {
            ids.emplace(s, alias->second);
            return alias->second;
        }
    }
    if (qt->isDependentType()) {
        amc::Type t;
        t.name = s;
        amc::assign_type_identity(t);
        t.size = t.align = 1;
        ids.emplace(s, t.id);
        module.types.push_back(std::move(t));
        return ids.at(s);
    }
    // A concrete template specialization: when the instantiation is complete
    // (the frontend owns instantiation), record its real layout and fields.
    // Otherwise fall back to an opaque record so a reference never crashes.
    if (qt->getAs<clang::TemplateSpecializationType>()) {
        // When the specialization was reached through a typedef alias (for
        // example `abix_span_i32`), use the alias as the exported ABI name.
        const bool alias_named = !member_typedef && original != s && plain_identifier(original);
        if (auto *record = qt->getAsCXXRecordDecl(); record && record->isCompleteDefinition()) {
            add_record(record, alias_named ? original : std::string());
            const auto found = ids.find(alias_named ? original : name(record));
            if (found != ids.end()) {
                ids[s] = found->second;
                return found->second;
            }
        }
        const std::string type_name = alias_named ? original : s;
        amc::Type t;
        t.name = type_name;
        t.kind = amc::TypeKind::RECORD;
        amc::assign_type_identity(t);
        t.size = 1;
        t.align = 1;
        t.flags = amc::type_opaque;
        ids.emplace(s, t.id);
        if (alias_named) ids.emplace(original, t.id);
        module.types.push_back(std::move(t));
        return ids.at(s);
    }
    if (const auto *record = qt->getAsCXXRecordDecl()) {
        const auto record_key = qt.getAsString();
        // A typedef alias of an instantiation (`abix_span_i32`) names the
        // concrete ABI entity; record it under the alias so it can be
        // lowered without an explicit export symbol. Restrict this to class
        // template specializations: a nested type or a plain typedef spelled
        // unqualified inside its scope (e.g. `reader` inside `Domain`, or
        // `LayoutHash` for `Hash128`) also differs from its canonical
        // spelling but is not an alias, and renaming the record after it
        // would produce a type name that is not valid in any namespace.
        const bool alias_named = !member_typedef
                              && original != s
                              && plain_identifier(original)
                              && llvm::isa<clang::ClassTemplateSpecializationDecl>(record);
        add_record(const_cast<clang::CXXRecordDecl *>(record), alias_named ? original : std::string());
        auto found = ids.find(alias_named ? original : record_key);
        if (found != ids.end()) {
            ids[s] = found->second;
            return found->second;
        }
        found = ids.find(name(record));
        if (found != ids.end()) {
            ids[s] = found->second;
            return found->second;
        }
        // Incomplete record (a forward declaration such as `struct Counter;`):
        // record it as opaque and register it so a self-referential reference
        // terminates instead of recursing forever. cv-qualifiers are dropped
        // so `DemoBuffer` and `const DemoBuffer` share one opaque type.
        const std::string opaque_name = name(record);
        auto existing = ids.find(opaque_name);
        if (existing != ids.end()) {
            ids.emplace(s, existing->second);
            return existing->second;
        }
        amc::Type t;
        t.name = opaque_name;
        t.kind = amc::TypeKind::RECORD;
        amc::assign_type_identity(t);
        t.size = 1;
        t.align = 1;
        t.flags = amc::type_opaque;
        ids.emplace(s, t.id);
        ids.emplace(opaque_name, t.id);
        module.types.push_back(std::move(t));
        return ids.at(s);
    }
    if (const auto *enumeration = qt->getAs<clang::EnumType>()) {
        add_enum(enumeration->getDecl());
        auto found = ids.find(name(enumeration->getDecl()));
        if (found != ids.end()) return found->second;
        return amc::type_identity(s);
    }
    amc::Type t;
    t.name = s;
    t.size = uint32_t(ctx.getTypeSize(qt) / 8);
    t.align = uint32_t(ctx.getTypeAlign(qt) / 8);
    t.kind = amc::TypeKind::PRIMITIVE;
    // Primitives are identified by their ABI descriptor, not their spelling,
    // so that ABI-equal types (long/long long, ...) share one TypeID and the
    // abstract C kind (double, long double) is preserved for target-dependent
    // projection (e.g. AVR `double == f32`). Non-scalar types keep the
    // spelling-based identity.
    uint32_t abi = 0;
    const std::string abi_key = primitive_abi_key(ctx, qt, abi);
    t.primitive_abi = abi;
    if (!abi_key.empty()) {
        t.id = amc::hash_text(abi_key, 0X54595045);
        const auto seen = primitive_ids.find(abi_key);
        if (seen != primitive_ids.end()) {
            ids.emplace(s, seen->second);
            return seen->second;
        }
        primitive_ids.emplace(abi_key, t.id);
    } else {
        t.id = amc::hash_text(s, 0X54595045);
    }
    clang::QualType pointee_type;
    bool is_pointer = false;
    if (const auto *p = qt->getAs<clang::PointerType>()) {
        t.kind = amc::TypeKind::POINTER;
        t.name = p->getPointeeType().getAsString() + "*";
        t.size = ctx.getTypeSize(qt) / 8;
        t.align = ctx.getTypeAlign(qt) / 8;
        is_pointer = true;
        pointee_type = p->getPointeeType();
    }
    if (const auto *a = llvm::dyn_cast<clang::ConstantArrayType>(qt.getTypePtr())) {
        t.kind = amc::TypeKind::ARRAY;
        t.array_count = uint32_t(a->getSize().getZExtValue());
        t.element_type = add_type(a->getElementType());
    }
    // Pointer identity is the pointee TypeID plus constness, not the spelling.
    // Resolve the pointee first; a record registers its TypeID before its
    // fields, so a self-referential `Node*` terminates.
    amc::Hash128 pointee_id{};
    if (is_pointer) {
        const clang::QualType unqualified = pointee_type.getUnqualifiedType();
        pointee_id = pointee_type->isFunctionType() ? amc::hash_text(pointee_type.getAsString(), 0X54595045)
                                                    : add_type(unqualified);
        if (!(pointee_id == amc::Hash128{})) t.id = amc::pointer_type_id(pointee_id, pointee_type.isConstQualified());
    }
    ids[s] = t.id;
    // Pointer spellings repeat (`Node*`, `Node *`, `const Node*`); reuse the
    // canonical TypeID instead of emitting a duplicate type record.
    for (const auto &existing : module.types)
        if (existing.id == t.id) return t.id;
    module.types.push_back(t);
    if (is_pointer && !pointee_type->isFunctionType() && !(pointee_id == amc::Hash128{})) {
        const uint32_t flags = pointee_type.isConstQualified() ? amc::pointee_const : 0U;
        module.pointees.push_back({t.id, pointee_id, flags});
    }
    return t.id;
}

uint32_t Extractor::access_flags(clang::AccessSpecifier access) {
    switch (access) {
        case clang::AS_public:    return amc::visibility_flags(amc::Visibility::PUBLIC);
        case clang::AS_protected: return amc::visibility_flags(amc::Visibility::PROTECTED);
        case clang::AS_private:   return amc::visibility_flags(amc::Visibility::PRIVATE);
        case clang::AS_none:      return amc::visibility_flags(amc::Visibility::NONE);
    }
    return 0;
}

uint32_t Extractor::calling_convention(clang::FunctionDecl *d) {
    const auto *prototype = d->getType()->getAs<clang::FunctionProtoType>();
    if (!prototype) return 0;
    // An explicit `ms_abi`/`sysv_abi` attribute is part of the contract even
    // when it names the host's default ABI: on a Windows target Clang records
    // `ms_abi` as `CC_C` because it is already the default, but keeps the
    // attribute on an `AttributedType`. The artifact would otherwise claim the
    // wrong call ABI for a cross-target module.
    for (const clang::Type *type = d->getType().getTypePtr(); type != nullptr;) {
        const auto *attributed = llvm::dyn_cast<clang::AttributedType>(type);
        if (!attributed) break;
        if (attributed->getAttrKind() == clang::attr::MSABI) return amc::function_cc_win64;
        if (attributed->getAttrKind() == clang::attr::SysVABI) return amc::function_cc_sysv64;
        type = attributed->getModifiedType().getTypePtr();
    }
    switch (prototype->getCallConv()) {
        case clang::CC_C:             return amc::function_cc_c;
        case clang::CC_X86StdCall:    return amc::function_cc_stdcall;
        case clang::CC_X86FastCall:   return amc::function_cc_fastcall;
        case clang::CC_X86ThisCall:   return amc::function_cc_thiscall;
        case clang::CC_X86_64SysV:    return amc::function_cc_sysv64;
        case clang::CC_Win64:         return amc::function_cc_win64;
        case clang::CC_X86VectorCall: return amc::function_cc_vectorcall;
        case clang::CC_X86RegCall:    return amc::function_cc_regcall;
        default:
            return d->hasAttr<clang::AArch64SVEPcsAttr>() ? amc::function_cc_aarch64_sve : amc::function_cc_unspecified;
    }
}

void Extractor::add_record(clang::CXXRecordDecl *d, const std::string &forced_name) {
    std::string record_name = forced_name.empty() ? name(d) : forced_name;
    if (forced_name.empty() && d->getName().empty()) {
        // An anonymous union/struct has no stable name: Clang's qualified
        // spelling contains the absolute file position. A per-parent ordinal
        // keeps the diagnostic and the projected name stable across checkouts.
        const clang::DeclContext *context = d->getDeclContext();
        std::string prefix;
        if (const auto *parent = llvm::dyn_cast<clang::NamedDecl>(clang::Decl::castFromDeclContext(context))) {
            const std::string parent_name = parent->getQualifiedNameAsString();
            if (!parent_name.empty()) prefix = parent_name + "::";
        }
        record_name = prefix + "__anonymous" + std::to_string(anonymous_counters[context]++);
    }
    if (ids.contains(record_name)) return;
    if (d->isDependentContext() || ctx.getCanonicalTagType(d)->isDependentType()) return;
    if (!d->isCompleteDefinition()) return;
    // Union and packed layouts are validated by Clang, but the projectors do
    // not generate union or packed bindings. Treat them as unsupported rather
    // than emitting a struct whose size, alignment or field offsets are wrong.
    std::string unsupported_reason;
    if (d->isUnion()) unsupported_reason = "union layout is not modelled; no union binding is generated";
    if (d->hasAttr<clang::PackedAttr>() || d->hasAttr<clang::MaxFieldAlignmentAttr>()) {
        if (!unsupported_reason.empty()) unsupported_reason += "; ";
        unsupported_reason += "packed record layout is not modelled; no packed binding is generated";
    }
    amc::Type identity;
    identity.name = record_name;
    const amc::Hash128 record_id = amc::assign_type_identity(identity);
    if (!unsupported_reason.empty()) report_unsupported(d, record_name, unsupported_reason, record_id, true);
    add_namespaces(d);
    amc::Type t;
    t.name = record_name;
    t.kind = amc::TypeKind::RECORD;
    t.string_encoding = identity.string_encoding;
    t.string_flags = identity.string_flags;
    if (d->getDescribedClassTemplate()) t.flags |= amc::type_template_primary;
    if (d->isPolymorphic() || d->getNumVBases() != 0) t.flags |= amc::type_polymorphic;
    // C++ `offsetof` is conditionally-supported unless the type is
    // standard-layout, and a private/protected member cannot be named in the
    // generated check expression at all. Record the fact once here; the C++
    // check emitter turns it into a size/alignment-only assertion.
    if (!d->isStandardLayout()) t.flags |= amc::type_non_standard_layout;
    t.id = record_id;
    auto &l = ctx.getASTRecordLayout(d);
    auto qt = ctx.getCanonicalTagType(d);
    t.size = uint32_t(ctx.getTypeSize(qt) / 8);
    t.align = uint32_t(ctx.getTypeAlign(qt) / 8);
    // Direct fields are collected separately: resolving a field type can add
    // nested record fields to the global table, and the parent's field range
    // must not absorb them.
    std::vector<amc::Field> own_fields;
    ids[record_name] = t.id;
    // Also resolve references spelled the Clang way (e.g. a specialization
    // named `abix_span<int>` exported under the alias `abix_span_i32`).
    ids[name(d)] = t.id;
    module.types.push_back(t);
    record_source(t.id, d->getLocation());
    const auto record_index = module.types.size() - 1;
    for (const auto &base : d->bases()) {
        amc::Field x;
        x.owner_type = t.id;
        x.name = base.getType().getAsString();
        x.type_id = add_type(base.getType());
        x.flags = amc::field_base | access_flags(base.getAccessSpecifier());
        if (const auto *base_record = base.getType()->getAsCXXRecordDecl()) {
            const clang::CharUnits offset =
                base.isVirtual() ? l.getVBaseClassOffset(base_record) : l.getBaseClassOffset(base_record);
            x.offset = static_cast<uint32_t>(offset.getQuantity());
        }
        own_fields.push_back(std::move(x));
    }
    for (auto *f : d->fields()) {
        // A flexible array member has no fixed size, so it cannot contribute a
        // stable field record; `add_type` would not even be able to size it.
        if (f->getType()->isIncompleteArrayType()) {
            const std::string fname = f->getName().empty() ? "(anonymous)" : f->getNameAsString();
            report_unsupported(
                f, record_name + "::" + fname, "flexible array member has no fixed size in the ABI model", t.id);
            continue;
        }
        // An unnamed bitfield is padding; it affects layout but needs no field.
        if (f->getName().empty()) {
            if (f->isBitField()) continue;
            // An anonymous struct/union member has no stable ABI name, and its
            // members are injected at overlapping offsets that the flat field
            // model cannot represent. Keep a synthetic layout-only field so an
            // accepted `[[ignore]]` still produces the right size and offsets.
            amc::Field placeholder;
            placeholder.owner_type = t.id;
            placeholder.name = "__anonymous" + std::to_string(f->getFieldIndex());
            placeholder.type_id = add_type(f->getType());
            placeholder.offset = uint32_t(l.getFieldOffset(f->getFieldIndex()) / 8);
            placeholder.flags = access_flags(f->getAccess());
            own_fields.push_back(std::move(placeholder));
            report_unsupported(
                f, record_name + "::(anonymous)", "anonymous struct/union member has no stable field name", t.id);
            continue;
        }
        const std::string fname = f->getNameAsString();
        if (const auto *field_record = f->getType()->getAsCXXRecordDecl();
            field_record != nullptr && !field_record->isCompleteDefinition()) {
            report_unsupported(
                f, record_name + "::" + fname, "field type is incomplete, so its layout is unknown", t.id);
        }
        // Skip if a field with the same name already exists in this type.
        // (libc++ std::string has both __long and __short inside an
        // anonymous union, each with fields named __data_, __size_, etc.)
        bool dup = false;
        for (const auto &existing : own_fields) {
            if (existing.name == fname) {
                dup = true;
                break;
            }
        }
        if (dup) {
            report_unsupported(f, record_name + "::" + fname,
                "field name collides with an earlier field; the later declaration is not projected", t.id);
            continue;
        }
        amc::Field x;
        x.owner_type = t.id;
        x.name = std::move(fname);
        x.type_id = add_type(f->getType());
        const uint64_t bit_offset = l.getFieldOffset(f->getFieldIndex());
        x.offset = uint32_t(bit_offset / 8);
        x.flags = access_flags(f->getAccess());
        if (f->isBitField()) {
            x.flags |= amc::field_bitfield;
            x.flags |= uint32_t(bit_offset % 8) << amc::field_bit_offset_shift;
            x.flags |= f->getBitWidthValue() << amc::field_bit_width_shift;
        }
        own_fields.push_back(std::move(x));
    }
    t.field_begin = uint32_t(module.fields.size());
    t.field_count = uint32_t(own_fields.size());
    t.layout_hash = amc::canonical_layout_hash(module, t, own_fields);
    for (auto &field : own_fields)
        module.fields.push_back(std::move(field));
    module.types[record_index].field_begin = t.field_begin;
    module.types[record_index].field_count = t.field_count;
    module.types[record_index].layout_hash = t.layout_hash;
}

void Extractor::add_enum(clang::EnumDecl *d) {
    add_namespaces(d);
    if (ids.count(name(d)) != 0) return;
    amc::Type t;
    t.name = name(d);
    t.kind = amc::TypeKind::ENUM;
    amc::assign_type_identity(t);
    t.size = uint32_t(ctx.getTypeSize(d->getIntegerType()) / 8);
    t.align = uint32_t(ctx.getTypeAlign(d->getIntegerType()) / 8);
    ids[t.name] = t.id;
    module.types.push_back(t);
    record_source(t.id, d->getLocation());
}

void Extractor::add_alias(clang::TypedefNameDecl *d) {
    add_namespaces(d);
    const auto alias_name = name(d);
    if (ids.contains(alias_name)) return;
    const auto underlying_type = d->getUnderlyingType();
    // An alias of a template instantiation names a concrete ABI entity:
    // record the instantiated record's layout under the alias name, so the
    // exported name is stable and valid in every target language. This is the
    // `span<int> -> abix_span_i32` step; it does not by itself claim the type
    // satisfies any ABIX-STD contract.
    if (auto *record = underlying_type.getCanonicalType()->getAsCXXRecordDecl();
        record && record->isCompleteDefinition() && llvm::isa<clang::ClassTemplateSpecializationDecl>(record)) {
        add_record(record, alias_name);
        const auto found = ids.find(alias_name);
        if (found != ids.end()) {
            ids[underlying_type.getAsString()] = found->second;
            ids[underlying_type.getCanonicalType().getAsString()] = found->second;
            return;
        }
    }
    amc::Type t;
    t.name = alias_name;
    t.kind = amc::TypeKind::ALIAS;
    amc::assign_type_identity(t);
    // Guard against incomplete underlying types (an uninstantiated template
    // must not be queried for its layout).
    if (underlying_type->isIncompleteType()) {
        t.size = t.align = 1;
    } else {
        t.size = uint32_t(ctx.getTypeSize(underlying_type) / 8);
        t.align = uint32_t(ctx.getTypeAlign(underlying_type) / 8);
    }
    ids[t.name] = t.id;
    const auto underlying = add_type(underlying_type);
    t.field_begin = uint32_t(module.fields.size());
    t.field_count = 1;
    module.types.push_back(t);
    record_source(t.id, d->getLocation());
    module.fields.push_back({t.id, "underlying", underlying, 0, 0});
}

void Extractor::add_inherited_methods(clang::CXXRecordDecl *d) {
    const std::string prefix = name(d) + "::";
    std::vector<std::string> methods;
    for (const auto &symbol : wanted)
        if (symbol.starts_with(prefix)) methods.push_back(symbol.substr(prefix.size()));
    if (methods.empty() || !d->isCompleteDefinition()) return;
    std::set<std::string> shadowed;
    for (const auto *method : d->methods())
        shadowed.insert(method->getNameAsString());
    std::vector<clang::CXXRecordDecl *> work;
    for (const auto &base : d->bases())
        if (auto *base_record = base.getType()->getAsCXXRecordDecl()) work.push_back(base_record);
    while (!work.empty()) {
        clang::CXXRecordDecl *base = work.back();
        work.pop_back();
        const std::string base_name = name(base);
        for (const auto *method : base->methods()) {
            const std::string method_name = method->getNameAsString();
            if (!std::ranges::contains(methods, method_name)) continue;
            if (shadowed.contains(method_name)) continue;
            const std::string qualified = base_name + "::" + method_name;
            bool recorded = false;
            for (const auto &function : module.functions)
                if (function.name == qualified) {
                    recorded = true;
                    break;
                }
            if (!recorded) add_function(const_cast<clang::CXXMethodDecl *>(method));
        }
        for (const auto *method : base->methods())
            shadowed.insert(method->getNameAsString());
        for (const auto &up : base->bases())
            if (auto *up_record = up.getType()->getAsCXXRecordDecl()) work.push_back(up_record);
    }
}

amc::Hash128 Extractor::register_native_type(const std::string &record_name) {
    auto found = ids.find(record_name);
    if (found != ids.end()) return found->second;
    amc::Type t;
    t.name = record_name;
    t.kind = amc::TypeKind::RECORD;
    amc::assign_type_identity(t);
    t.size = t.align = 1;
    ids.emplace(record_name, t.id);
    module.types.push_back(std::move(t));
    return module.types.back().id;
}

bool Extractor::detect_native(
    clang::QualType qt, const amc::lang::AdaptDecl *&decl, NativeKind &kind, clang::QualType &element) {
    decl = nullptr;
    kind = NativeKind::NONE;
    const bool lvalue_ref = qt->isLValueReferenceType();
    if (lvalue_ref && !qt.getNonReferenceType().isConstQualified()) return false;
    const clang::QualType value = qt.getNonReferenceType().getUnqualifiedType();
    const auto *record = value->getAsCXXRecordDecl();
    if (record == nullptr) return false;
    const std::string qualified = record->getQualifiedNameAsString();
    NativeKind candidate = NativeKind::NONE;
    if (qualified == "std::basic_string")
        candidate = NativeKind::STRING;
    else if (qualified == "std::basic_string_view")
        candidate = NativeKind::STRING_VIEW;
    else if (qualified == "std::vector")
        candidate = NativeKind::VECTOR;
    else if (qualified == "std::span")
        candidate = NativeKind::SPAN;
    else
        return false;
    const auto *spec = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    if (spec == nullptr) return false;
    const auto &args = spec->getTemplateArgs();
    if (args.size() < 1 || args[0].getKind() != clang::TemplateArgument::Type) return false;
    if (candidate == NativeKind::STRING || candidate == NativeKind::STRING_VIEW) {
        // The code unit must be C `char`; the boundary view is UTF-8 bytes.
        const clang::QualType unit = args[0].getAsType().getUnqualifiedType();
        if (!unit->isCharType() || ctx.getTypeSize(unit) != 8) return false;
        element = unit;
    } else {
        const clang::QualType value_type = args[0].getAsType();
        if (candidate == NativeKind::SPAN && !value_type.isConstQualified()) return false;
        element = value_type.getUnqualifiedType();
    }
    for (const auto &adapt : adapts) {
        if (native_kind_of(adapt.native) != candidate) continue;
        if ((candidate == NativeKind::VECTOR || candidate == NativeKind::SPAN)
            && !element_matches(adapt.element, element))
            continue;
        decl = &adapt;
        kind = candidate;
        return true;
    }
    return false;
}

bool Extractor::element_matches(const std::string &declared, clang::QualType element) const {
    if (declared.empty()) return false;
    if (normalise_element(declared) == normalise_element(element.getAsString())
        || normalise_element(declared) == normalise_element(element.getCanonicalType().getAsString()))
        return true;
    uint32_t size = 0;
    bool is_signed = false;
    if (!fixed_width_int(declared, size, is_signed)) return false;
    const clang::QualType canonical = element.getCanonicalType();
    return canonical->isIntegerType()
        && ctx.getTypeSize(canonical) / 8 == size
        && canonical->isSignedIntegerType() == is_signed;
}

void Extractor::add_function(clang::FunctionDecl *d) {
    amc::Function f;
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(d)) {
        if (const auto *owner = method->getParent()) {
            f.owner_type = amc::type_identity(name(owner));
            if (ids.count(name(owner)) == 0) add_record(const_cast<clang::CXXRecordDecl *>(owner));
        }
    }
    f.name = name(d);
    f.symbol = symbol(d);
    f.calling_convention = calling_convention(d);
    f.flags = access_flags(d->getAccess());
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(d); method != nullptr && !method->isStatic())
        f.flags |= amc::function_has_this;
    if (const auto *prototype = d->getType()->getAs<clang::FunctionProtoType>();
        prototype != nullptr && prototype->isVariadic())
        f.flags |= amc::function_variadic;
    f.return_type = add_type(d->getReturnType());
    for (auto *p : d->parameters()) {
        amc::Parameter q;
        q.name = p->getNameAsString();
        const amc::lang::AdaptDecl *decl = nullptr;
        NativeKind kind = NativeKind::NONE;
        clang::QualType element;
        if (detect_native(p->getType(), decl, kind, element)) {
            NativeAdapt adapt;
            adapt.kind = static_cast<uint32_t>(kind);
            adapt.element = element.getAsString();
            adapt.element_id = add_type(element);
            adapt.target = decl->target;
            adapt.native_type = register_native_type(native_type_name(kind, adapt.element));
            adaptations.push_back(std::move(adapt));
            q.type_id = adaptations.back().native_type;
        } else {
            q.type_id = add_type(p->getType());
        }
        f.params.push_back(q);
    }
    f.signature = amc::signature_hash(f);
    module.functions.push_back(std::move(f));
}

}   // namespace skl::amc::lang::frontend::cpp

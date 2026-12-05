// amc-rustc-helper — stable Rust semantic/layout probe.
//
// The helper deliberately does not link `rustc_driver` or any other
// compiler-private crate. It parses the public Rust syntax with `syn`, asks
// rustc for stable target facts (`rustc -vV`, `rustc --print cfg`) and asks a
// generated probe crate for `size_of` / `align_of` / `offset_of!`. The probe is
// compiled and run with the active stable toolchain.
//
// The output remains the `amc.rust.semantic/1` envelope consumed by `amc-rust`.

use cargo_metadata::MetadataCommand;
use clap::Parser;
use quote::ToTokens;
use serde_json::{json, Map, Value};

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::{SystemTime, UNIX_EPOCH};

const SCHEMA: &str = "amc.rust.semantic/1";
const HELPER_VERSION: &str = "0.2.0";

#[derive(Debug, Parser)]
#[command(name = "amc-rustc-helper", version = HELPER_VERSION, about = "Emit amc.rust.semantic/1 for AMC")]
struct Cli {
    /// Rust crate name passed to the probe.
    #[arg(long)]
    crate_name: String,
    /// Rust edition; defaults to the Cargo package edition.
    #[arg(long)]
    edition: Option<String>,
    /// Root Rust source file.
    #[arg(long)]
    source: PathBuf,
    /// Write the document here instead of stdout.
    #[arg(long)]
    output: Option<PathBuf>,
    /// Cross-compilation target triple.
    #[arg(long)]
    target: Option<String>,
    /// Cargo manifest; discovered above `--source` when omitted.
    #[arg(long)]
    manifest_path: Option<PathBuf>,
    /// Additional Cargo features (comma separated, additive).
    #[arg(long, value_delimiter = ',')]
    features: Vec<String>,
    /// Explicit generic instance, repeatable: Template=arg1,arg2
    #[arg(long = "instantiate", action = clap::ArgAction::Append)]
    instantiate: Vec<String>,
}

struct CargoDependency {
    name: String,
    requirement: String,
    kind: String,
    optional: bool,
    path: Option<String>,
}

struct CargoFacts {
    name: String,
    edition: String,
    features: Vec<String>,
    package_id: String,
    manifest_path: String,
    workspace_root: String,
    target_directory: String,
    workspace_members: Vec<String>,
    default_members: Vec<String>,
    dependencies: Vec<CargoDependency>,
}

struct RustcFacts {
    host: String,
    release: String,
}

struct TargetFacts {
    triple: String,
    arch: String,
    os: String,
    abi: String,
    pointer_bits: u32,
    endianness: String,
    c_long_bits: u32,
}

#[derive(Clone)]
struct FieldInfo {
    name: String,
    ty: String,
    offset: u32,
    probe_public: bool,
}

#[derive(Clone)]
struct TypeInfo {
    name: String,
    path: String,
    id: String,
    kind: String,
    repr: Vec<String>,
    generic: bool,
    underlying: Option<String>,
    size: u32,
    align: u32,
    fields: Vec<FieldInfo>,
    variants: Vec<Value>,
    probe_expr: Option<String>,
}

struct ProbeType {
    type_index: usize,
    expr: String,
    fields: Vec<(usize, String)>,
}

struct Ctx {
    crate_name: String,
    local_names: BTreeSet<String>,
    types: Vec<TypeInfo>,
    functions: Vec<Value>,
    generic_entries: BTreeMap<String, Value>,
    generic_instances: BTreeMap<String, Vec<String>>,
    errors: BTreeMap<String, Value>,
    lifetimes: Vec<Value>,
    trait_objects: Vec<Value>,
    async_functions: Vec<Value>,
    containers: Vec<Value>,
    traits: Vec<Value>,
    probe_types: Vec<ProbeType>,
}

impl Ctx {
    fn new(crate_name: String) -> Self {
        Self {
            crate_name,
            local_names: BTreeSet::new(),
            types: Vec::new(),
            functions: Vec::new(),
            generic_entries: BTreeMap::new(),
            generic_instances: BTreeMap::new(),
            errors: BTreeMap::new(),
            lifetimes: Vec::new(),
            trait_objects: Vec::new(),
            async_functions: Vec::new(),
            containers: Vec::new(),
            traits: Vec::new(),
            probe_types: Vec::new(),
        }
    }

    fn rust_id(&self, spelling: &str) -> String {
        if spelling.starts_with("rust:") {
            spelling.to_string()
        } else {
            format!("rust:{spelling}")
        }
    }

    fn local_path(&self, module: &[String], name: &str) -> String {
        if module.is_empty() {
            name.to_string()
        } else {
            format!("{}::{name}", module.join("::"))
        }
    }

    fn id_for(&self, module: &[String], name: &str) -> String {
        if module.is_empty() {
            format!("rust:{}::{name}", self.crate_name)
        } else {
            format!("rust:{}::{}::{name}", self.crate_name, module.join("::"))
        }
    }

    fn add_type(&mut self, info: TypeInfo) -> usize {
        self.types.push(info);
        self.types.len() - 1
    }
}

fn main() {
    if let Err(error) = run() {
        eprintln!("{error}");
        std::process::exit(1);
    }
}

fn run() -> Result<(), String> {
    let cli = Cli::parse();
    let rustc = rustc_facts()?;
    let target = target_facts(cli.target.as_deref(), &rustc)?;
    let cargo = cargo_facts(&cli);
    let edition = cli
        .edition
        .clone()
        .or_else(|| cargo.as_ref().map(|facts| facts.edition.clone()))
        .unwrap_or_else(|| "2021".to_string());

    let source = fs::canonicalize(&cli.source)
        .map_err(|error| format!("cannot canonicalize source {}: {error}", cli.source.display()))?;
    let text =
        fs::read_to_string(&source).map_err(|error| format!("cannot read source {}: {error}", source.display()))?;
    let file = syn::parse_file(&text).map_err(|error| format!("cannot parse {}: {error}", source.display()))?;

    let mut ctx = Ctx::new(cli.crate_name.clone());
    ctx.local_names = collect_local_names(&file.items);
    let module_root = source.parent().unwrap_or_else(|| Path::new("."));
    ctx.walk_items(&file.items, &[], module_root)?;

    // Explicit `--instantiate Template=arg1,arg2` requests.
    let mut requests = Vec::new();
    for spec in &cli.instantiate {
        let Some((template, args)) = spec.split_once('=') else {
            continue;
        };
        let args: Vec<String> = args
            .split(',')
            .map(str::trim)
            .filter(|arg| !arg.is_empty())
            .map(str::to_string)
            .collect();
        if !template.is_empty() && !args.is_empty() {
            requests.push((template.to_string(), args));
        }
    }
    ctx.materialize_instances(&requests);

    let probe = run_probe(&ctx, &source, &edition, &rustc, &target)?;
    ctx.apply_probe(&probe, &target);

    let cargo_value = cargo.as_ref().map(cargo_json);
    let crate_name = cargo
        .as_ref()
        .map(|facts| facts.name.clone())
        .unwrap_or_else(|| cli.crate_name.clone());
    let crate_value = json!({
        "name": crate_name,
        "edition": edition,
        "features": cargo.as_ref().map(|facts| facts.features.clone()).unwrap_or_else(|| {
            let mut features = cli.features.clone();
            features.sort();
            features.dedup();
            features
        }),
    });
    let document = json!({
        "schema": SCHEMA,
        "producer": {
            "kind": "rustc-helper",
            "version": HELPER_VERSION,
            "rustc": rustc.release,
        },
        "target": {
            "triple": target.triple,
            "arch": target.arch,
            "os": target.os,
            "abi": target.abi,
            "pointer_bits": target.pointer_bits,
            "endianness": target.endianness,
            "c_long_bits": target.c_long_bits,
        },
        "crate": crate_value,
        "cargo": cargo_value,
        "types": ctx.types_json(),
        "functions": ctx.functions,
        "generics": ctx.generic_entries.values().cloned().collect::<Vec<_>>(),
        "traits": ctx.traits,
        "errors": ctx.errors.values().cloned().collect::<Vec<_>>(),
        "lifetimes": ctx.lifetimes,
        "trait_objects": ctx.trait_objects,
        "async_functions": ctx.async_functions,
        "containers": ctx.containers,
        "provenance": {
            "source": display_source_path(&source),
            "rustc": rustc.release,
        },
    });

    let text =
        serde_json::to_string_pretty(&document).map_err(|error| format!("cannot serialize helper JSON: {error}"))?;
    if let Some(path) = cli.output {
        fs::write(&path, text + "\n").map_err(|error| format!("cannot write {}: {error}", path.display()))?;
    } else {
        println!("{text}");
    }
    Ok(())
}

fn display_source_path(path: &Path) -> String {
    let text = path.display().to_string();
    // `canonicalize` yields a verbatim `\\?\` path on Windows. The prefix is a
    // loader detail, not part of the provenance contract, so drop it (and
    // restore the UNC spelling for network shares).
    #[cfg(windows)]
    {
        if let Some(rest) = text.strip_prefix(r"\\?\UNC\") {
            return format!(r"\\{rest}");
        }
        if let Some(rest) = text.strip_prefix(r"\\?\") {
            return rest.to_string();
        }
    }
    text
}

fn rustc_facts() -> Result<RustcFacts, String> {
    let output = Command::new("rustc")
        .arg("-vV")
        .stdin(Stdio::null())
        .output()
        .map_err(|error| format!("cannot run rustc -vV: {error}"))?;
    if !output.status.success() {
        return Err(format!(
            "rustc -vV failed: {}",
            String::from_utf8_lossy(&output.stderr).trim()
        ));
    }
    let text = String::from_utf8_lossy(&output.stdout);
    let host = text
        .lines()
        .find_map(|line| line.strip_prefix("host:"))
        .map(str::trim)
        .ok_or_else(|| "rustc -vV did not report a host triple".to_string())?;
    let release = text
        .lines()
        .find_map(|line| line.strip_prefix("release:"))
        .map(str::trim)
        .ok_or_else(|| "rustc -vV did not report a release".to_string())?;
    Ok(RustcFacts {
        host: host.to_string(),
        release: release.to_string(),
    })
}

fn normalize_linux_vendor(triple: &str) -> String {
    triple.replacen("-pc-linux-", "-unknown-linux-", 1)
}

fn same_target(left: &str, right: &str) -> bool {
    left == right || normalize_linux_vendor(left) == normalize_linux_vendor(right)
}

fn target_triple_candidates(triple: &str) -> Vec<String> {
    let mut candidates = vec![triple.to_string()];
    // LLVM and some C++ toolchains spell the generic Linux target with vendor
    // `pc`, while rustc ships the same target as `unknown`. Accept both and let
    // rustc pick the spelling it knows instead of failing the whole build.
    if triple.contains("-pc-linux-") {
        let alternate = triple.replacen("-pc-linux-", "-unknown-linux-", 1);
        if alternate != triple {
            candidates.push(alternate);
        }
    } else if triple.contains("-unknown-linux-") {
        let alternate = triple.replacen("-unknown-linux-", "-pc-linux-", 1);
        if alternate != triple {
            candidates.push(alternate);
        }
    }
    candidates
}

fn target_facts_for(triple: &str) -> Result<TargetFacts, String> {
    let output = Command::new("rustc")
        .args(["--print", "cfg", "--target"])
        .arg(triple)
        .stdin(Stdio::null())
        .output()
        .map_err(|error| format!("cannot run rustc --print cfg: {error}"))?;
    if !output.status.success() {
        return Err(format!(
            "rustc --print cfg --target {triple} failed: {}",
            String::from_utf8_lossy(&output.stderr).trim()
        ));
    }
    let cfg = String::from_utf8_lossy(&output.stdout);
    let value = |key: &str| -> Option<String> {
        cfg.lines().find_map(|line| {
            let (name, rest) = line.split_once('=')?;
            if name != key {
                return None;
            }
            Some(rest.trim().trim_matches('"').to_string())
        })
    };
    let arch = value("target_arch").unwrap_or_else(|| "unknown".into());
    let os = value("target_os").unwrap_or_else(|| "unknown".into());
    let abi = value("target_env").unwrap_or_else(|| "unknown".into());
    let pointer_bits = value("target_pointer_width")
        .and_then(|width| width.parse().ok())
        .ok_or_else(|| format!("rustc did not report target_pointer_width for {triple}"))?;
    let endianness = value("target_endian").unwrap_or_else(|| "little".into());
    let c_long_bits = if os == "windows" { 32 } else { pointer_bits };
    Ok(TargetFacts {
        triple: triple.to_string(),
        arch,
        os,
        abi,
        pointer_bits,
        endianness,
        c_long_bits,
    })
}

fn target_facts(target: Option<&str>, rustc: &RustcFacts) -> Result<TargetFacts, String> {
    let requested = target.unwrap_or(&rustc.host).to_string();
    let mut last_error = String::new();
    for candidate in target_triple_candidates(&requested) {
        match target_facts_for(&candidate) {
            Ok(facts) => return Ok(facts),
            Err(error) => last_error = error,
        }
    }
    Err(last_error)
}

fn discover_manifest(source: &Path) -> Option<PathBuf> {
    let mut directory = source.parent()?.to_path_buf();
    loop {
        let candidate = directory.join("Cargo.toml");
        if candidate.is_file() {
            return Some(candidate);
        }
        if !directory.pop() {
            return None;
        }
    }
}

fn cargo_facts(cli: &Cli) -> Option<CargoFacts> {
    let manifest = cli.manifest_path.clone().or_else(|| discover_manifest(&cli.source))?;
    let mut command = MetadataCommand::new();
    command.no_deps();
    command.manifest_path(&manifest);
    let metadata = command.exec().ok()?;
    let target = fs::canonicalize(&manifest).ok()?;
    for package in &metadata.packages {
        let package_manifest = fs::canonicalize(package.manifest_path.as_std_path()).ok();
        if package_manifest.as_ref() != Some(&target) {
            continue;
        }
        let mut features = cli.features.clone();
        features.extend(package.features.keys().cloned());
        features.sort();
        features.dedup();
        let dependencies = package
            .dependencies
            .iter()
            .map(|dependency| CargoDependency {
                name: dependency.name.clone(),
                requirement: dependency.req.to_string(),
                kind: dependency.kind.to_string(),
                optional: dependency.optional,
                path: dependency.path.as_ref().map(ToString::to_string),
            })
            .collect();
        let default_members = if metadata.workspace_default_members.is_available() {
            metadata
                .workspace_default_members
                .iter()
                .map(ToString::to_string)
                .collect()
        } else {
            Vec::new()
        };
        return Some(CargoFacts {
            name: package.name.to_string(),
            edition: package.edition.to_string(),
            features,
            package_id: package.id.to_string(),
            manifest_path: package.manifest_path.to_string(),
            workspace_root: metadata.workspace_root.to_string(),
            target_directory: metadata.target_directory.to_string(),
            workspace_members: metadata.workspace_members.iter().map(ToString::to_string).collect(),
            default_members,
            dependencies,
        });
    }
    None
}

fn cargo_json(facts: &CargoFacts) -> Value {
    json!({
        "package_id": facts.package_id,
        "manifest_path": facts.manifest_path,
        "workspace_root": facts.workspace_root,
        "target_directory": facts.target_directory,
        "edition": facts.edition,
        "workspace_members": facts.workspace_members,
        "default_members": facts.default_members,
        "dependencies": facts.dependencies.iter().map(|dependency| json!({
            "name": dependency.name,
            "requirement": dependency.requirement,
            "kind": dependency.kind,
            "optional": dependency.optional,
            "path": dependency.path,
        })).collect::<Vec<_>>(),
    })
}

fn collect_local_names(items: &[syn::Item]) -> BTreeSet<String> {
    let mut names = BTreeSet::new();
    for item in items {
        match item {
            syn::Item::Struct(item) => {
                names.insert(item.ident.to_string());
            }
            syn::Item::Enum(item) => {
                names.insert(item.ident.to_string());
            }
            syn::Item::Union(item) => {
                names.insert(item.ident.to_string());
            }
            syn::Item::Type(item) => {
                names.insert(item.ident.to_string());
            }
            syn::Item::Trait(item) => {
                names.insert(item.ident.to_string());
            }
            syn::Item::Mod(item) => {
                names.insert(item.ident.to_string());
                if let Some((_, items)) = &item.content {
                    names.extend(collect_local_names(items));
                }
            }
            _ => {}
        }
    }
    names
}

fn attrs(attrs: &[syn::Attribute], name: &str) -> Vec<String> {
    let mut out = Vec::new();
    for attr in attrs {
        if !attr.path().is_ident(name) {
            continue;
        }
        let parsed = attr.parse_args_with(syn::punctuated::Punctuated::<syn::Meta, syn::Token![,]>::parse_terminated);
        if let Ok(entries) = parsed {
            for entry in entries {
                let text = entry.to_token_stream().to_string().replace(' ', "");
                out.push(text);
            }
        }
    }
    out
}

fn has_attr(attrs: &[syn::Attribute], name: &str) -> bool {
    attrs.iter().any(|attr| attr.path().is_ident(name))
}

fn export_name_from_meta(meta: &syn::Meta) -> Option<String> {
    match meta {
        syn::Meta::NameValue(value) if value.path.is_ident("export_name") => {
            if let syn::Expr::Lit(syn::ExprLit {
                lit: syn::Lit::Str(text),
                ..
            }) = &value.value
            {
                return Some(text.value());
            }
            None
        }
        // Edition 2024 spells it as `#[unsafe(export_name = "...")]`.
        syn::Meta::List(list) if list.path.is_ident("unsafe") => list
            .parse_args::<syn::Meta>()
            .ok()
            .and_then(|nested| export_name_from_meta(&nested)),
        _ => None,
    }
}

fn export_name(attrs: &[syn::Attribute], fallback: &str) -> String {
    for attr in attrs {
        if let Some(name) = export_name_from_meta(&attr.meta) {
            return name;
        }
    }
    fallback.to_string()
}

fn visibility(vis: &syn::Visibility) -> &'static str {
    if matches!(vis, syn::Visibility::Public(_)) {
        "public"
    } else {
        "private"
    }
}

fn generic_params(generics: &syn::Generics) -> Vec<Value> {
    generics
        .params
        .iter()
        .enumerate()
        .map(|(index, parameter)| match parameter {
            syn::GenericParam::Type(parameter) => json!({
                "index": index,
                "name": parameter.ident.to_string(),
                "kind": "type",
                "default": parameter.default.as_ref().map(|(_, ty)| ty.to_token_stream().to_string()),
            }),
            syn::GenericParam::Const(parameter) => json!({
                "index": index,
                "name": parameter.ident.to_string(),
                "kind": "const",
                "default": parameter.default.as_ref().map(|(_, expr)| expr.to_token_stream().to_string()),
            }),
            syn::GenericParam::Lifetime(parameter) => json!({
                "index": index,
                "name": parameter.lifetime.to_string(),
                "kind": "lifetime",
                "default": null,
            }),
        })
        .collect()
}

fn where_clause(generics: &syn::Generics) -> Vec<String> {
    generics
        .where_clause
        .as_ref()
        .map(|clause| {
            clause
                .predicates
                .iter()
                .map(|predicate| predicate.to_token_stream().to_string())
                .collect()
        })
        .unwrap_or_default()
}

fn generic_map(generics: &syn::Generics) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    for parameter in &generics.params {
        match parameter {
            syn::GenericParam::Type(parameter) => {
                out.insert(parameter.ident.to_string(), parameter.ident.to_string());
            }
            syn::GenericParam::Const(parameter) => {
                out.insert(parameter.ident.to_string(), parameter.ident.to_string());
            }
            syn::GenericParam::Lifetime(parameter) => {
                out.insert(parameter.lifetime.to_string(), parameter.lifetime.to_string());
            }
        }
    }
    out
}

fn spell_path(path: &syn::Path, ctx: &Ctx, module: &[String], args: &BTreeMap<String, String>) -> String {
    let mut segments = Vec::new();
    for segment in &path.segments {
        let mut text = segment.ident.to_string();
        if let syn::PathArguments::AngleBracketed(arguments) = &segment.arguments {
            let mut values = Vec::new();
            for argument in &arguments.args {
                match argument {
                    syn::GenericArgument::Type(ty) => values.push(spell_type(ty, ctx, module, args)),
                    syn::GenericArgument::Const(expr) => {
                        let value = expr.to_token_stream().to_string();
                        values.push(args.get(&value).cloned().unwrap_or(value));
                    }
                    syn::GenericArgument::Lifetime(lifetime) => values.push(lifetime.to_string()),
                    other => values.push(other.to_token_stream().to_string()),
                }
            }
            text.push('<');
            text.push_str(&values.join(", "));
            text.push('>');
        }
        segments.push(text);
    }
    let first = path
        .segments
        .first()
        .map(|segment| segment.ident.to_string())
        .unwrap_or_default();
    let joined = segments.join("::");
    if first == "crate" {
        if segments.len() == 1 {
            return ctx.crate_name.clone();
        }
        return format!("{}::{}", ctx.crate_name, segments[1..].join("::"));
    }
    if first == "self" || first == "super" {
        return joined;
    }
    if ctx.local_names.contains(&first)
        && !matches!(
            first.as_str(),
            "Option" | "Box" | "String" | "Vec" | "Result" | "Some" | "None"
        )
    {
        if segments.len() == 1 && !module.is_empty() {
            return format!("{}::{}::{}", ctx.crate_name, module.join("::"), joined);
        }
        return format!("{}::{}", ctx.crate_name, joined);
    }
    joined
}

fn spell_type(ty: &syn::Type, ctx: &Ctx, module: &[String], args: &BTreeMap<String, String>) -> String {
    match ty {
        syn::Type::Path(path) => {
            if path.qself.is_none() {
                if let Some(segment) = path.path.segments.last() {
                    if segment.arguments.is_none() {
                        if let Some(value) = args.get(&segment.ident.to_string()) {
                            return value.clone();
                        }
                    }
                }
                spell_path(&path.path, ctx, module, args)
            } else {
                ty.to_token_stream().to_string()
            }
        }
        syn::Type::Ptr(pointer) => {
            let qualifier = if matches!(pointer.mutability, syn::PointerMutability::Mut(_)) {
                "*mut"
            } else {
                "*const"
            };
            format!("{qualifier} {}", spell_type(&pointer.elem, ctx, module, args))
        }
        syn::Type::Reference(reference) => {
            let mut text = if reference.mutability.is_some() { "&mut " } else { "&" }.to_string();
            text.push_str(&spell_type(&reference.elem, ctx, module, args));
            text
        }
        syn::Type::Array(array) => {
            let length = array.len.to_token_stream().to_string();
            let length = args.get(&length).cloned().unwrap_or(length);
            format!("[{}; {}]", spell_type(&array.elem, ctx, module, args), length)
        }
        syn::Type::Slice(slice) => format!("[{}]", spell_type(&slice.elem, ctx, module, args)),
        syn::Type::Tuple(tuple) => {
            let values = tuple
                .elems
                .iter()
                .map(|element| spell_type(element, ctx, module, args))
                .collect::<Vec<_>>();
            format!("({})", values.join(", "))
        }
        syn::Type::TraitObject(object) => {
            let values = object
                .bounds
                .iter()
                .map(|bound| bound.to_token_stream().to_string())
                .collect::<Vec<_>>();
            format!("dyn {}", values.join(" + "))
        }
        syn::Type::ImplTrait(object) => {
            let values = object
                .bounds
                .iter()
                .map(|bound| bound.to_token_stream().to_string())
                .collect::<Vec<_>>();
            format!("impl {}", values.join(" + "))
        }
        syn::Type::Group(group) => spell_type(&group.elem, ctx, module, args),
        syn::Type::Paren(paren) => spell_type(&paren.elem, ctx, module, args),
        syn::Type::Never(_) => "!".to_string(),
        syn::Type::Infer(_) => "_".to_string(),
        other => other.to_token_stream().to_string(),
    }
}

fn probe_expr(module: &[String], name: &str) -> String {
    if module.is_empty() {
        format!("fixture::{name}")
    } else {
        format!("fixture::{}::{name}", module.join("::"))
    }
}

fn file_for_module(root: &Path, module: &syn::ItemMod) -> Option<PathBuf> {
    let name = module.ident.to_string();
    let direct = root.join(format!("{name}.rs"));
    if direct.is_file() {
        return Some(direct);
    }
    let nested = root.join(&name).join("mod.rs");
    if nested.is_file() {
        return Some(nested);
    }
    None
}

fn pattern_name(pat: &syn::Pat) -> String {
    match pat {
        syn::Pat::Ident(ident) => ident.ident.to_string(),
        syn::Pat::Wild(_) => "_".to_string(),
        other => other.to_token_stream().to_string(),
    }
}

fn return_type(output: &syn::ReturnType, ctx: &Ctx, module: &[String], args: &BTreeMap<String, String>) -> String {
    match output {
        syn::ReturnType::Default => "()".to_string(),
        syn::ReturnType::Type(_, ty) => spell_type(ty, ctx, module, args),
    }
}

fn abi_text(abi: Option<&syn::Abi>) -> String {
    abi.map(|abi| {
        let text = abi.to_token_stream().to_string();
        text.trim_start_matches("extern").trim().trim_matches('"').to_string()
    })
    .unwrap_or_else(|| "Rust".to_string())
}

fn function_value(
    ctx: &Ctx,
    module: &[String],
    name: &str,
    sig: &syn::Signature,
    _attrs: &[syn::Attribute],
    vis: &syn::Visibility,
    kind: &str,
    owner: Option<&str>,
    symbol: Option<String>,
) -> Value {
    let args = BTreeMap::new();
    let parameters = sig
        .inputs
        .iter()
        .filter_map(|argument| match argument {
            syn::FnArg::Typed(typed) => Some(json!({
                "name": pattern_name(&typed.pat),
                "type": ctx.rust_id(&spell_type(&typed.ty, ctx, module, &args)),
            })),
            syn::FnArg::Receiver(_) => None,
        })
        .collect::<Vec<_>>();
    let path = ctx.local_path(module, name);
    json!({
        "name": name,
        "path": path,
        "symbol": symbol.unwrap_or_else(|| name.to_string()),
        "abi": abi_text(sig.abi.as_ref()),
        "visibility": visibility(vis),
        "kind": kind,
        "owner": owner,
        "return_type": ctx.rust_id(&return_type(&sig.output, ctx, module, &args)),
        "has_receiver": sig.inputs.iter().any(|argument| matches!(argument, syn::FnArg::Receiver(_))),
        "parameters": parameters,
    })
}

impl Ctx {
    fn walk_items(&mut self, items: &[syn::Item], module: &[String], root: &Path) -> Result<(), String> {
        for item in items {
            match item {
                syn::Item::Struct(item) => self.add_struct(item, module),
                syn::Item::Enum(item) => self.add_enum(item, module),
                syn::Item::Union(item) => self.add_union(item, module),
                syn::Item::Type(item) => self.add_alias(item, module),
                syn::Item::Trait(item) => self.add_trait(item, module),
                syn::Item::Impl(item) => self.add_impl(item, module),
                syn::Item::Fn(item) => self.maybe_add_function(item, module),
                syn::Item::ForeignMod(item) => self.add_foreign_mod(item, module),
                syn::Item::Mod(item) => {
                    if let Some((_, nested)) = &item.content {
                        let mut path = module.to_vec();
                        path.push(item.ident.to_string());
                        self.walk_items(nested, &path, root)?;
                    } else if let Some(file) = file_for_module(root, item) {
                        let text = fs::read_to_string(&file)
                            .map_err(|error| format!("cannot read {}: {error}", file.display()))?;
                        let parsed = syn::parse_file(&text)
                            .map_err(|error| format!("cannot parse {}: {error}", file.display()))?;
                        let mut path = module.to_vec();
                        path.push(item.ident.to_string());
                        let directory = file.parent().unwrap_or(root);
                        self.walk_items(&parsed.items, &path, directory)?;
                    }
                }
                _ => {}
            }
        }
        Ok(())
    }

    fn add_struct(&mut self, item: &syn::ItemStruct, module: &[String]) {
        let name = item.ident.to_string();
        let path = self.local_path(module, &name);
        let id = self.id_for(module, &name);
        let generics = generic_params(&item.generics);
        let generic = !generics.is_empty();
        let mut fields = Vec::new();
        if let syn::Fields::Named(named) = &item.fields {
            for field in &named.named {
                let Some(ident) = &field.ident else { continue };
                // The probe is compiled outside the source module, so it cannot
                // read a private field's offset. Omitting the field is safer
                // than emitting a guessed offset 0.
                if !matches!(field.vis, syn::Visibility::Public(_)) {
                    continue;
                }
                fields.push(FieldInfo {
                    name: ident.to_string(),
                    ty: spell_type(&field.ty, self, module, &generic_map(&item.generics)),
                    offset: 0,
                    probe_public: true,
                });
            }
        } else if let syn::Fields::Unnamed(unnamed) = &item.fields {
            for (index, field) in unnamed.unnamed.iter().enumerate() {
                fields.push(FieldInfo {
                    name: index.to_string(),
                    ty: spell_type(&field.ty, self, module, &generic_map(&item.generics)),
                    offset: 0,
                    probe_public: false,
                });
            }
        }
        if let syn::Fields::Named(named) = &item.fields {
            for field in &named.named {
                let text = spell_type(&field.ty, self, module, &BTreeMap::new());
                if contains_trait_object(&field.ty) {
                    self.trait_objects.push(json!({
                        "owner": id,
                        "context": "field",
                        "type": text,
                    }));
                }
            }
        }
        for parameter in &item.generics.params {
            if let syn::GenericParam::Lifetime(lifetime) = parameter {
                self.lifetimes.push(json!({
                    "owner": id,
                    "name": lifetime.lifetime.to_string(),
                    "bounds": lifetime.bounds.iter().map(|bound| bound.to_token_stream().to_string()).collect::<Vec<_>>(),
                    "late_bound": 0,
                }));
            }
        }
        let info = TypeInfo {
            name: path.clone(),
            path: path.clone(),
            id: id.clone(),
            kind: "record".into(),
            repr: attrs(&item.attrs, "repr"),
            generic,
            underlying: None,
            size: 0,
            align: 1,
            fields,
            variants: Vec::new(),
            probe_expr: if generic { None } else { Some(probe_expr(module, &name)) },
        };
        let index = if generic {
            self.add_type(info)
        } else {
            let index = self.add_type(info);
            let fields_for_probe = self.types[index]
                .fields
                .iter()
                .enumerate()
                .filter(|(_, field)| field.probe_public)
                .map(|(field_index, field)| (field_index, field.name.clone()))
                .collect::<Vec<_>>();
            if let Some(expr) = self.types[index].probe_expr.clone() {
                self.probe_types.push(ProbeType {
                    type_index: index,
                    expr,
                    fields: fields_for_probe,
                });
            }
            index
        };
        if generic {
            self.add_generic_entry(&path, &id, &generics, &where_clause(&item.generics), "type");
        }
        let _ = index;
    }

    fn add_enum(&mut self, item: &syn::ItemEnum, module: &[String]) {
        let name = item.ident.to_string();
        let path = self.local_path(module, &name);
        let id = self.id_for(module, &name);
        let generics = generic_params(&item.generics);
        let generic = !generics.is_empty();
        let mut index = 0u64;
        let variants = item
            .variants
            .iter()
            .map(|variant| {
                let discriminant = variant
                    .discriminant
                    .as_ref()
                    .map(|(_, expr)| expr.to_token_stream().to_string())
                    .unwrap_or_else(|| {
                        let value = index;
                        index += 1;
                        value.to_string()
                    });
                json!({
                    "name": variant.ident.to_string(),
                    "discriminant": discriminant,
                    "payload": null,
                })
            })
            .collect::<Vec<_>>();
        let info = TypeInfo {
            name: path.clone(),
            path: path.clone(),
            id: id.clone(),
            kind: "enum".into(),
            repr: attrs(&item.attrs, "repr"),
            generic,
            underlying: None,
            size: 0,
            align: 1,
            fields: Vec::new(),
            variants,
            probe_expr: if generic { None } else { Some(probe_expr(module, &name)) },
        };
        let index = self.add_type(info);
        if !generic {
            if let Some(expr) = self.types[index].probe_expr.clone() {
                self.probe_types.push(ProbeType {
                    type_index: index,
                    expr,
                    fields: Vec::new(),
                });
            }
        } else {
            self.add_generic_entry(&path, &id, &generics, &where_clause(&item.generics), "type");
        }
    }

    fn add_union(&mut self, item: &syn::ItemUnion, module: &[String]) {
        let name = item.ident.to_string();
        let path = self.local_path(module, &name);
        let id = self.id_for(module, &name);
        let generics = generic_params(&item.generics);
        let generic = !generics.is_empty();
        let fields = item
            .fields
            .named
            .iter()
            .map(|field| FieldInfo {
                name: field.ident.as_ref().map(ToString::to_string).unwrap_or_default(),
                ty: spell_type(&field.ty, self, module, &generic_map(&item.generics)),
                offset: 0,
                probe_public: false,
            })
            .collect::<Vec<_>>();
        let info = TypeInfo {
            name: path.clone(),
            path: path.clone(),
            id: id.clone(),
            kind: "union".into(),
            repr: attrs(&item.attrs, "repr"),
            generic,
            underlying: None,
            size: 0,
            align: 1,
            fields,
            variants: Vec::new(),
            probe_expr: if generic { None } else { Some(probe_expr(module, &name)) },
        };
        let index = self.add_type(info);
        if !generic {
            if let Some(expr) = self.types[index].probe_expr.clone() {
                self.probe_types.push(ProbeType {
                    type_index: index,
                    expr,
                    fields: Vec::new(),
                });
            }
        } else {
            self.add_generic_entry(&path, &id, &generics, &where_clause(&item.generics), "type");
        }
    }

    fn add_alias(&mut self, item: &syn::ItemType, module: &[String]) {
        let name = item.ident.to_string();
        let path = self.local_path(module, &name);
        let id = self.id_for(module, &name);
        let underlying = spell_type(&item.ty, self, module, &BTreeMap::new());
        let info = TypeInfo {
            name: path.clone(),
            path: path.clone(),
            id: id.clone(),
            kind: "alias".into(),
            repr: attrs(&item.attrs, "repr"),
            generic: false,
            underlying: Some(underlying.clone()),
            size: 0,
            align: 1,
            fields: Vec::new(),
            variants: Vec::new(),
            probe_expr: Some(probe_expr(module, &name)),
        };
        let index = self.add_type(info);
        if let Some(expr) = self.types[index].probe_expr.clone() {
            self.probe_types.push(ProbeType {
                type_index: index,
                expr,
                fields: Vec::new(),
            });
        }
        // A concrete alias of a local generic (`type WrapperI32 = Wrapper<i32>`)
        // also publishes the concrete instance.
        if let syn::Type::Path(path_ty) = &*item.ty {
            if let Some(segment) = path_ty.path.segments.last() {
                if let syn::PathArguments::AngleBracketed(arguments) = &segment.arguments {
                    let template = segment.ident.to_string();
                    let args = arguments
                        .args
                        .iter()
                        .filter_map(|argument| match argument {
                            syn::GenericArgument::Type(ty) => Some(spell_type(ty, self, module, &BTreeMap::new())),
                            syn::GenericArgument::Const(expr) => Some(expr.to_token_stream().to_string()),
                            _ => None,
                        })
                        .collect::<Vec<_>>();
                    if !args.is_empty() {
                        self.add_instance(&template, &args, module);
                    }
                }
            }
        }
    }

    fn add_generic_entry(&mut self, path: &str, id: &str, params: &[Value], where_clause: &[String], kind: &str) {
        self.generic_entries.entry(path.to_string()).or_insert_with(|| {
            json!({
                "id": id,
                "name": path.rsplit("::").next().unwrap_or(path),
                "path": path,
                "kind": kind,
                "parameters": params,
                "where_clause": where_clause,
                "instances": [],
            })
        });
    }

    fn add_instance(&mut self, template: &str, args: &[String], module: &[String]) {
        let Some(index) = self
            .types
            .iter()
            .position(|ty| ty.path.ends_with(template) && ty.generic)
        else {
            return;
        };
        let base = self.types[index].path.clone();
        let parameters = self
            .generic_entries
            .get(&base)
            .and_then(|entry| entry.get("parameters"))
            .and_then(Value::as_array)
            .cloned()
            .unwrap_or_default();
        if parameters.is_empty() || parameters.len() != args.len() {
            return;
        }
        for (parameter, arg) in parameters.iter().zip(args.iter()) {
            let kind = parameter.get("kind").and_then(Value::as_str).unwrap_or("type");
            if kind == "const" {
                if arg.parse::<u128>().is_err() {
                    return;
                }
            } else if kind == "type" {
                let primitive = matches!(
                    arg.as_str(),
                    "i8" | "i16"
                        | "i32"
                        | "i64"
                        | "i128"
                        | "isize"
                        | "u8"
                        | "u16"
                        | "u32"
                        | "u64"
                        | "u128"
                        | "usize"
                        | "f32"
                        | "f64"
                        | "bool"
                        | "char"
                );
                if !primitive
                    && !self
                        .types
                        .iter()
                        .any(|ty| ty.path == *arg || ty.path.rsplit("::").next() == Some(arg.as_str()))
                {
                    return;
                }
            }
        }
        let name = format!("{template}<{}>", args.join(", "));
        let id = if module.is_empty() {
            format!("rust:{}::{}", self.crate_name, name)
        } else {
            format!("rust:{}::{}::{}", self.crate_name, module.join("::"), name)
        };
        let instance_path = match base.rsplit_once("::") {
            Some((prefix, _)) => format!("{prefix}::{name}"),
            None => name.clone(),
        };
        if self.types.iter().any(|ty| ty.id == id) {
            self.generic_instances.entry(template.to_string()).or_default().push(id);
            return;
        }
        let mut generic_args = BTreeMap::new();
        for (parameter, value) in self.types[index]
            .fields
            .iter()
            .flat_map(|_| Vec::<String>::new())
            .zip(args.iter())
        {
            let _ = (parameter, value);
        }
        let template_generic_names = self
            .generic_entries
            .get(&base)
            .and_then(|entry| entry.get("parameters"))
            .and_then(Value::as_array)
            .map(|parameters| {
                parameters
                    .iter()
                    .filter_map(|parameter| parameter.get("name").and_then(Value::as_str))
                    .map(str::to_string)
                    .collect::<Vec<_>>()
            })
            .unwrap_or_default();
        for (name, value) in template_generic_names.iter().zip(args.iter()) {
            generic_args.insert(name.clone(), value.clone());
        }
        let mut fields = Vec::new();
        for field in &self.types[index].fields {
            fields.push(FieldInfo {
                name: field.name.clone(),
                ty: if generic_args.is_empty() {
                    field.ty.clone()
                } else {
                    substitute_type(&field.ty, &generic_args)
                },
                offset: 0,
                probe_public: field.probe_public,
            });
        }
        let instance = TypeInfo {
            name: name.clone(),
            path: instance_path,
            id: id.clone(),
            kind: self.types[index].kind.clone(),
            repr: self.types[index].repr.clone(),
            generic: false,
            underlying: None,
            size: 0,
            align: 1,
            fields,
            variants: Vec::new(),
            probe_expr: Some(format!(
                "fixture::{base}<{}>",
                args.iter().map(|arg| probe_arg(arg)).collect::<Vec<_>>().join(", ")
            )),
        };
        let instance_index = self.add_type(instance);
        self.probe_types.push(ProbeType {
            type_index: instance_index,
            expr: self.types[instance_index].probe_expr.clone().unwrap_or_default(),
            fields: self.types[instance_index]
                .fields
                .iter()
                .enumerate()
                .filter(|(_, field)| field.probe_public)
                .map(|(field_index, field)| (field_index, field.name.clone()))
                .collect(),
        });
        self.generic_instances
            .entry(template.to_string())
            .or_default()
            .push(id.clone());
        if let Some(entry) = self.generic_entries.get_mut(&base) {
            if let Some(instances) = entry.get_mut("instances").and_then(Value::as_array_mut) {
                instances.push(Value::String(id));
            }
        }
    }

    fn materialize_instances(&mut self, requests: &[(String, Vec<String>)]) {
        for (template, args) in requests {
            let args = args
                .iter()
                .map(|arg| self.canonical_instance_arg(arg))
                .collect::<Vec<_>>();
            self.add_instance(template, &args, &[]);
        }
    }

    fn canonical_instance_arg(&self, arg: &str) -> String {
        if arg.chars().next().is_some_and(|ch| ch.is_ascii_digit() || ch == '\'') {
            return arg.to_string();
        }
        if arg.contains("::") {
            return arg.to_string();
        }
        if matches!(
            arg,
            "i8" | "i16"
                | "i32"
                | "i64"
                | "i128"
                | "isize"
                | "u8"
                | "u16"
                | "u32"
                | "u64"
                | "u128"
                | "usize"
                | "f32"
                | "f64"
                | "bool"
                | "char"
        ) {
            return arg.to_string();
        }
        self.types
            .iter()
            .find(|ty| ty.path.rsplit("::").next() == Some(arg))
            .map(|ty| ty.path.clone())
            .unwrap_or_else(|| arg.to_string())
    }

    fn maybe_add_function(&mut self, item: &syn::ItemFn, module: &[String]) {
        let abi = abi_text(item.sig.abi.as_ref());
        let exported = abi == "C" || has_attr(&item.attrs, "no_mangle") || has_attr(&item.attrs, "export_name");
        if item.sig.asyncness.is_some() {
            self.async_functions.push(json!({
                "name": item.sig.ident.to_string(),
                "path": self.local_path(module, &item.sig.ident.to_string()),
            }));
        }
        let owner = self.id_for(module, &item.sig.ident.to_string());
        self.scan_type_objects(&item.sig, module, "parameter", &owner);
        self.scan_containers(&item.sig, module, "parameter", &owner);
        if !exported {
            return;
        }
        let name = item.sig.ident.to_string();
        let symbol = export_name(&item.attrs, &name);
        let value = function_value(
            self,
            module,
            &name,
            &item.sig,
            &item.attrs,
            &item.vis,
            "free",
            None,
            Some(symbol),
        );
        self.collect_error(&value, module);
        self.functions.push(value);
    }

    fn add_foreign_mod(&mut self, item: &syn::ItemForeignMod, module: &[String]) {
        for foreign in &item.items {
            let syn::ForeignItem::Fn(function) = foreign else {
                continue;
            };
            let name = function.sig.ident.to_string();
            let symbol = export_name(&function.attrs, &name);
            let mut sig = function.sig.clone();
            sig.abi = Some(item.abi.clone());
            let value = function_value(
                self,
                module,
                &name,
                &sig,
                &function.attrs,
                &function.vis,
                "free",
                None,
                Some(symbol),
            );
            self.collect_error(&value, module);
            self.functions.push(value);
        }
    }

    fn add_trait(&mut self, item: &syn::ItemTrait, module: &[String]) {
        let name = item.ident.to_string();
        let path = self.local_path(module, &name);
        let id = self.id_for(module, &name);
        let mut methods = Vec::new();
        let mut associated = Vec::new();
        for entry in &item.items {
            match entry {
                syn::TraitItem::Fn(method) => {
                    let name = method.sig.ident.to_string();
                    methods.push(json!({
                        "name": name,
                        "path": format!("{}::{}", path, name),
                        "has_receiver": method.sig.inputs.iter().any(|input| matches!(input, syn::FnArg::Receiver(_))),
                        "required": method.default.is_none(),
                        "abi": abi_text(method.sig.abi.as_ref()),
                        "return_type": return_type(&method.sig.output, self, module, &BTreeMap::new()),
                        "parameters": method.sig.inputs.iter().filter_map(|input| match input {
                            syn::FnArg::Typed(typed) => Some(json!({
                                "name": pattern_name(&typed.pat),
                                "type": spell_type(&typed.ty, self, module, &BTreeMap::new()),
                            })),
                            syn::FnArg::Receiver(_) => None,
                        }).collect::<Vec<_>>(),
                    }));
                }
                syn::TraitItem::Type(ty) => associated.push(json!({
                    "name": ty.ident.to_string(),
                    "kind": "type",
                })),
                _ => {}
            }
        }
        let value = json!({
            "kind": "trait",
            "id": id,
            "name": name,
            "path": path,
            "parameters": generic_params(&item.generics),
            "where_clause": where_clause(&item.generics),
            "supertraits": item.supertraits.iter().map(|bound| bound.to_token_stream().to_string()).collect::<Vec<_>>(),
            "associated_types": associated,
            "methods": methods,
        });
        self.traits.push(value);
    }

    fn add_impl(&mut self, item: &syn::ItemImpl, module: &[String]) {
        let self_type = self.rust_id(&spell_type(&item.self_ty, self, module, &BTreeMap::new()));
        let trait_name = item
            .trait_
            .as_ref()
            .map(|(path, _)| self.rust_id(&spell_path(path, self, module, &BTreeMap::new())));
        let mut methods = Vec::new();
        let mut associated = Vec::new();
        for entry in &item.items {
            match entry {
                syn::ImplItem::Fn(method) => {
                    let name = method.sig.ident.to_string();
                    methods.push(json!({
                        "name": name,
                        "path": format!("{}::{}", self_type, name),
                        "has_receiver": method.sig.inputs.iter().any(|input| matches!(input, syn::FnArg::Receiver(_))),
                        "required": false,
                        "abi": abi_text(method.sig.abi.as_ref()),
                        "return_type": return_type(&method.sig.output, self, module, &BTreeMap::new()),
                        "parameters": method.sig.inputs.iter().filter_map(|input| match input {
                            syn::FnArg::Typed(typed) => Some(json!({
                                "name": pattern_name(&typed.pat),
                                "type": spell_type(&typed.ty, self, module, &BTreeMap::new()),
                            })),
                            syn::FnArg::Receiver(_) => None,
                        }).collect::<Vec<_>>(),
                    }));
                }
                syn::ImplItem::Type(ty) => associated.push(json!({
                    "name": ty.ident.to_string(),
                    "kind": "type",
                    "value": self.rust_id(&spell_type(&ty.ty, self, module, &BTreeMap::new())),
                })),
                _ => {}
            }
        }
        self.traits.push(json!({
            "kind": "impl",
            "self_type": self_type,
            "trait": trait_name,
            "negative": false,
            "parameters": generic_params(&item.generics),
            "where_clause": where_clause(&item.generics),
            "associated_types": associated,
            "methods": methods,
        }));
        // Associated extern "C" functions are ABI functions too.
        for entry in &item.items {
            let syn::ImplItem::Fn(method) = entry else { continue };
            let abi = abi_text(method.sig.abi.as_ref());
            if abi != "C" && !has_attr(&method.attrs, "no_mangle") && !has_attr(&method.attrs, "export_name") {
                continue;
            }
            let name = method.sig.ident.to_string();
            let owner = self_type.clone();
            let symbol = export_name(&method.attrs, &name);
            let kind = if method
                .sig
                .inputs
                .iter()
                .any(|input| matches!(input, syn::FnArg::Receiver(_)))
            {
                "method"
            } else {
                "associated"
            };
            let value = function_value(
                self,
                module,
                &name,
                &method.sig,
                &method.attrs,
                &method.vis,
                kind,
                Some(&owner),
                Some(symbol),
            );
            self.collect_error(&value, module);
            self.functions.push(value);
        }
    }

    fn scan_type_objects(&mut self, sig: &syn::Signature, module: &[String], context: &str, owner: &str) {
        for input in &sig.inputs {
            let syn::FnArg::Typed(typed) = input else { continue };
            let text = spell_type(&typed.ty, self, module, &BTreeMap::new());
            if text.contains("dyn ") || contains_trait_object(&typed.ty) {
                self.trait_objects.push(json!({
                    "owner": self.rust_id(owner),
                    "context": context,
                    "type": text,
                }));
            }
        }
        if let syn::ReturnType::Type(_, ty) = &sig.output {
            let text = spell_type(ty, self, module, &BTreeMap::new());
            if contains_trait_object(ty) {
                self.trait_objects.push(json!({
                    "owner": self.rust_id(owner),
                    "context": "return",
                    "type": text,
                }));
            }
        }
    }

    fn scan_containers(&mut self, sig: &syn::Signature, module: &[String], context: &str, owner: &str) {
        for input in &sig.inputs {
            let syn::FnArg::Typed(typed) = input else { continue };
            if let Some((container, element)) = container_of(&typed.ty, self, module) {
                self.containers.push(json!({
                    "container": container,
                    "element": element,
                    "context": context,
                    "owner": self.rust_id(owner),
                }));
            }
        }
    }

    fn collect_error(&mut self, function: &Value, module: &[String]) {
        let Some(return_type) = function.get("return_type").and_then(Value::as_str) else {
            return;
        };
        let text = return_type.strip_prefix("rust:").unwrap_or(return_type);
        let error_name = if let Some(inner) = text.strip_prefix("Result<").and_then(|value| value.strip_suffix('>')) {
            inner
                .split(',')
                .next_back()
                .map(str::trim)
                .unwrap_or_default()
                .to_string()
        } else {
            text.to_string()
        };
        let simple = error_name.rsplit("::").next().unwrap_or(&error_name);
        let Some(entry) = self
            .types
            .iter()
            .find(|ty| ty.kind == "enum" && ty.path.ends_with(simple))
        else {
            return;
        };
        let key = entry.id.clone();
        let function_path = function
            .get("path")
            .and_then(Value::as_str)
            .unwrap_or_default()
            .to_string();
        let error = self.errors.entry(key.clone()).or_insert_with(|| {
            json!({
                "id": entry.id,
                "name": simple,
                "kind": "enum",
                "variants": entry.variants,
                "functions": [],
            })
        });
        if let Some(functions) = error.get_mut("functions").and_then(Value::as_array_mut) {
            let path = if function_path.contains("::") {
                format!("rust:{}::{}", self.crate_name, function_path)
            } else {
                format!("rust:{}::{}", self.crate_name, function_path)
            };
            if !functions.iter().any(|value| value.as_str() == Some(&path)) {
                functions.push(Value::String(path));
            }
        }
        let _ = module;
    }

    fn types_json(&self) -> Vec<Value> {
        self.types
            .iter()
            .map(|ty| {
                let mut object = Map::new();
                object.insert("id".into(), Value::String(ty.id.clone()));
                object.insert("name".into(), Value::String(ty.name.clone()));
                object.insert("path".into(), Value::String(ty.path.clone()));
                object.insert("kind".into(), Value::String(ty.kind.clone()));
                object.insert(
                    "repr".into(),
                    Value::Array(ty.repr.iter().cloned().map(Value::String).collect()),
                );
                object.insert("generic".into(), Value::Bool(ty.generic));
                object.insert("size".into(), json!(ty.size));
                object.insert("align".into(), json!(ty.align));
                object.insert(
                    "underlying".into(),
                    ty.underlying.clone().map(Value::String).unwrap_or(Value::Null),
                );
                object.insert(
                    "fields".into(),
                    Value::Array(
                        ty.fields
                            .iter()
                            .map(|field| {
                                json!({
                                    "name": field.name,
                                    "offset": field.offset,
                                    "type": self.rust_id(&field.ty),
                                })
                            })
                            .collect(),
                    ),
                );
                if !ty.variants.is_empty() {
                    object.insert("variants".into(), Value::Array(ty.variants.clone()));
                }
                Value::Object(object)
            })
            .collect()
    }

    fn apply_probe(&mut self, probe: &HashMap<String, u32>, target: &TargetFacts) {
        for (index, ty) in self.types.iter_mut().enumerate() {
            if let Some(size) = probe.get(&format!("T{index}.size")) {
                ty.size = *size;
            }
            if let Some(align) = probe.get(&format!("T{index}.align")) {
                ty.align = *align;
            }
            for (field_index, field) in ty.fields.iter_mut().enumerate() {
                if let Some(offset) = probe.get(&format!("T{index}.F{field_index}")) {
                    field.offset = *offset;
                }
            }
        }
        let _ = target;
    }
}

fn substitute_type(text: &str, args: &BTreeMap<String, String>) -> String {
    let mut out = String::new();
    let mut token = String::new();
    let flush = |out: &mut String, token: &mut String| {
        if token.is_empty() {
            return;
        }
        out.push_str(args.get(token).map(String::as_str).unwrap_or(token));
        token.clear();
    };
    for ch in text.chars() {
        if ch.is_alphanumeric() || ch == '_' {
            token.push(ch);
        } else {
            flush(&mut out, &mut token);
            out.push(ch);
        }
    }
    flush(&mut out, &mut token);
    out
}

fn probe_arg(arg: &str) -> String {
    let trimmed = arg.trim();
    if trimmed
        .chars()
        .next()
        .is_some_and(|ch| ch.is_ascii_digit() || ch == '\'')
    {
        return trimmed.to_string();
    }
    let path = trimmed.to_string();
    if path.starts_with("crate::") {
        return format!("fixture::{}", path.trim_start_matches("crate::"));
    }
    if path.contains("::") {
        return format!("fixture::{path}");
    }
    if matches!(
        path.as_str(),
        "i8" | "i16"
            | "i32"
            | "i64"
            | "i128"
            | "isize"
            | "u8"
            | "u16"
            | "u32"
            | "u64"
            | "u128"
            | "usize"
            | "f32"
            | "f64"
            | "bool"
            | "char"
    ) {
        return path;
    }
    format!("fixture::{path}")
}

fn contains_trait_object(ty: &syn::Type) -> bool {
    match ty {
        syn::Type::TraitObject(_) => true,
        syn::Type::Reference(reference) => contains_trait_object(&reference.elem),
        syn::Type::Ptr(pointer) => contains_trait_object(&pointer.elem),
        syn::Type::Path(path) => path.path.segments.iter().any(|segment| {
            if let syn::PathArguments::AngleBracketed(arguments) = &segment.arguments {
                arguments.args.iter().any(|argument| match argument {
                    syn::GenericArgument::Type(ty) => contains_trait_object(ty),
                    _ => false,
                })
            } else {
                false
            }
        }),
        _ => false,
    }
}

fn container_of(ty: &syn::Type, ctx: &Ctx, module: &[String]) -> Option<(String, Option<String>)> {
    let syn::Type::Path(path) = ty else { return None };
    let segment = path.path.segments.last()?;
    let name = segment.ident.to_string();
    let container = match name.as_str() {
        "Option" => "option",
        "Box" => "box",
        "String" => "string",
        "Vec" => "vec",
        _ => return None,
    };
    let element = if name == "String" {
        None
    } else if let syn::PathArguments::AngleBracketed(arguments) = &segment.arguments {
        arguments.args.iter().find_map(|argument| match argument {
            syn::GenericArgument::Type(ty) => Some(ctx.rust_id(&spell_type(ty, ctx, module, &BTreeMap::new()))),
            _ => None,
        })
    } else {
        None
    };
    Some((container.to_string(), element))
}

fn run_probe(
    ctx: &Ctx,
    source: &Path,
    edition: &str,
    rustc: &RustcFacts,
    target_facts: &TargetFacts,
) -> Result<HashMap<String, u32>, String> {
    // `target_facts.triple` is the spelling rustc accepted. Comparing that
    // instead of the requested spelling lets `-pc-linux-gnu` and
    // `-unknown-linux-gnu` both reach the host probe.
    if !same_target(&target_facts.triple, &rustc.host) {
        return Err(format!(
            "stable layout probe can only run for the host target ({}); cross-target layout still requires [target] + the AMC parser",
            rustc.host
        ));
    }
    let stamp = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or_default();
    let directory = env::temp_dir().join(format!("amc-rust-probe-{}-{stamp}", std::process::id()));
    fs::create_dir_all(&directory).map_err(|error| format!("cannot create probe directory: {error}"))?;
    let probe_path = directory.join("probe.rs");
    let executable = directory.join(if cfg!(windows) { "probe.exe" } else { "probe" });

    let mut source_text = String::new();
    source_text.push_str("use std::mem::{align_of, offset_of, size_of};\n");
    source_text.push_str(&format!("#[path = {:?}]\nmod fixture;\n", source.display().to_string()));
    source_text.push_str("fn main() {\n");
    source_text.push_str("    println!(\"target.pointer_bits {}\", size_of::<usize>() * 8);\n");
    source_text.push_str("    println!(\"target.c_long_bits {}\", size_of::<std::os::raw::c_long>() * 8);\n");
    source_text.push_str("    println!(\"target.endianness {}\", if cfg!(target_endian = \"little\") { \"little\" } else { \"big\" });\n");
    for probe in &ctx.probe_types {
        source_text.push_str(&format!(
            "    println!(\"T{}.size {{}}\", size_of::<{}>());\n",
            probe.type_index, probe.expr
        ));
        source_text.push_str(&format!(
            "    println!(\"T{}.align {{}}\", align_of::<{}>());\n",
            probe.type_index, probe.expr
        ));
        for (field_index, field_name) in &probe.fields {
            if field_name.chars().all(|ch| ch.is_ascii_digit()) {
                continue;
            }
            source_text.push_str(&format!(
                "    println!(\"T{}.F{} {{}}\", offset_of!({}, {}));\n",
                probe.type_index, field_index, probe.expr, field_name
            ));
        }
    }
    source_text.push_str("}\n");
    fs::write(&probe_path, source_text).map_err(|error| format!("cannot write probe: {error}"))?;

    let mut command = Command::new("rustc");
    command.arg("--edition").arg(edition);
    // Use the accepted spelling, not the requested one: `pc` and `unknown`
    // Linux vendor spellings denote the same target.
    command.arg("--target").arg(&target_facts.triple);
    command.arg(&probe_path).arg("-o").arg(&executable);
    let compiled = command
        .stdin(Stdio::null())
        .output()
        .map_err(|error| format!("cannot run rustc probe: {error}"))?;
    if !compiled.status.success() {
        let _ = fs::remove_dir_all(&directory);
        return Err(format!(
            "rustc probe failed:\n{}",
            String::from_utf8_lossy(&compiled.stderr).trim()
        ));
    }
    let output = Command::new(&executable)
        .stdin(Stdio::null())
        .output()
        .map_err(|error| format!("cannot run layout probe: {error}"))?;
    let _ = fs::remove_dir_all(&directory);
    if !output.status.success() {
        return Err(format!(
            "layout probe failed:\n{}",
            String::from_utf8_lossy(&output.stderr).trim()
        ));
    }
    let mut values = HashMap::new();
    for line in String::from_utf8_lossy(&output.stdout).lines() {
        let Some((name, value)) = line.split_once(' ') else {
            continue;
        };
        if let Ok(value) = value.trim().parse::<u32>() {
            values.insert(name.to_string(), value);
        }
    }
    // Target facts from the probe are authoritative for the host.
    if let Some(pointer_bits) = values.get("target.pointer_bits") {
        if *pointer_bits != target_facts.pointer_bits {
            return Err(format!(
                "probe pointer width {pointer_bits} differs from rustc cfg {}",
                target_facts.pointer_bits
            ));
        }
    }
    Ok(values)
}

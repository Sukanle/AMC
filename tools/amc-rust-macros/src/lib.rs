//! Attribute macros for AMC Rust source markers.
//!
//! `#[amc(expose)]` on a type definition injects `#[repr(C)]` (the layout AMC
//! requires for a C ABI record) and lets the AMC Rust frontend select the type
//! without an `[[import]].symbols` entry. On a function it is a pass-through
//! marker. `#[abix(...)]` carries ABIX contract metadata and is a pass-through.
//!
//! The macros use only `proc_macro` from the standard library: no external
//! dependencies, so the crate builds with a plain `rustc --crate-type
//! proc-macro`.

extern crate proc_macro;

use proc_macro::{TokenStream, TokenTree};

fn is_type_item(item: &TokenStream) -> bool {
    let mut tokens = item.clone().into_iter().peekable();
    while let Some(token) = tokens.next() {
        match token {
            TokenTree::Punct(punct) if punct.as_char() == '#' => {
                if matches!(tokens.peek(), Some(TokenTree::Group(_))) {
                    tokens.next();
                }
            }
            TokenTree::Ident(ident) => match ident.to_string().as_str() {
                "struct" | "enum" | "union" => return true,
                "fn" | "const" | "static" | "type" | "impl" | "trait" | "mod" | "use" => return false,
                _ => {}
            },
            _ => {}
        }
    }
    false
}

fn has_repr(item: &TokenStream) -> bool {
    let mut tokens = item.clone().into_iter();
    while let Some(token) = tokens.next() {
        if let TokenTree::Punct(punct) = token {
            if punct.as_char() != '#' {
                continue;
            }
            if let Some(TokenTree::Group(group)) = tokens.next() {
                if let Some(TokenTree::Ident(ident)) = group.stream().into_iter().next() {
                    if ident.to_string() == "repr" {
                        return true;
                    }
                }
            }
        }
    }
    false
}

#[proc_macro_attribute]
pub fn amc(attr: TokenStream, item: TokenStream) -> TokenStream {
    if attr.to_string().trim() == "expose" && is_type_item(&item) && !has_repr(&item) {
        let repr: TokenStream = "#[repr(C)]".parse().expect("valid repr attribute");
        repr.into_iter().chain(item).collect()
    } else {
        item
    }
}

#[proc_macro_attribute]
pub fn abix(_attr: TokenStream, item: TokenStream) -> TokenStream {
    if is_type_item(&item) && !has_repr(&item) {
        let repr: TokenStream = "#[repr(C)]".parse().expect("valid repr attribute");
        repr.into_iter().chain(item).collect()
    } else {
        item
    }
}

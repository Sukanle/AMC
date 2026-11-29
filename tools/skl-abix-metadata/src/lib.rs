#![no_std]

//! Experimental shared reader for the ABIX Metadata Region.
//!
//! The implementation lives in `CodeIn/Rust/MetaData.rs` and is included here
//! so the embedded projection and this crate share one source of truth. The
//! crate is local while the generated Rust projection is being slimmed down and
//! is deliberately `publish = false`.

include!("../../../CodeIn/Rust/MetaData.rs");

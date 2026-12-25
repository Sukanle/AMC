// Fixture for Rust source attributes: `#[amc(expose)]` selects records and
// free functions; `#[abix(expose, name = "...")]` names the C ABI entry.

use amc_macros::{abix, amc};

#[amc(expose)]
pub struct RustAttrsPoint {
    pub x: i32,
    pub y: i32,
}

#[amc(expose)]
pub fn rust_attrs_add(a: i32, b: i32) -> i32 {
    a + b
}

#[amc(expose)]
#[abix(expose, name = "rust_attrs_renamed")]
pub fn rust_attrs_scale(value: i32) -> i32 {
    value * 2
}

#[amc(expose)]
pub unsafe fn rust_attrs_unsafe(value: i32) -> i32 {
    value
}

#[amc(expose)]
pub fn rust_attrs_point_sum(point: RustAttrsPoint) -> i32 {
    point.x + point.y
}

pub fn rust_attrs_only_toml(value: i32) -> i32 {
    value + 1
}

// Contract attributes: `#[abix(...)]` on records and functions feeds the same
// `.attrs.toml` sidecar as C++ `[[abix(...)]]`, overriding conflicting TOML.
#[amc(expose)]
#[abix(owned, create = "rust_attrs_owned_make", destroy = "rust_attrs_owned_drop")]
pub struct RustAttrsOwned {
    pub value: i32,
}

#[amc(expose)]
#[abix(contract, returns = "owned", release = "rust_attrs_owned_drop")]
pub fn rust_attrs_owned_make(value: i32) -> *mut RustAttrsOwned {
    Box::into_raw(Box::new(RustAttrsOwned { value }))
}

#[amc(expose)]
pub fn rust_attrs_owned_drop(ptr: *mut RustAttrsOwned) {
    if !ptr.is_null() {
        unsafe {
            drop(Box::from_raw(ptr));
        }
    }
}

#[amc(expose)]
#[abix(interface, name = "RustAttrsShape", version = 1, methods = ["rust_attrs_area"])]
pub struct RustAttrsShape {
    pub side: i32,
}

#[amc(expose)]
#[abix(implements, interface = "RustAttrsShape", methods = ["rust_attrs_area"])]
pub struct RustAttrsSquare {
    pub side: i32,
}

#[amc(expose)]
pub fn rust_attrs_area(side: i32) -> i32 {
    side * side
}

#[amc(expose)]
#[abix(error-set, name = "RustAttrsIoSet", domain = "0x1003000000000001",
        condition = "invalid_argument",
        codes = [{ name = "open_failed", value = 1, condition = "invalid_argument" },
                 { name = "denied", value = 2 }])]
pub struct RustAttrsIoSet {
    pub marker: i32,
}

#[amc(expose)]
#[abix(error, domain = "0x1003000000000001", error_set = "RustAttrsIoSet",
        condition = "invalid_argument", status = "return", success = 0, value = -1)]
pub fn rust_attrs_compute(value: i32) -> i32 {
    value
}

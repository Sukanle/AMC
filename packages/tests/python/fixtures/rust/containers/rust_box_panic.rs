// Destroy-panic fixture: a Rust provider owns a type whose destructor panics.
// The generated destroy thunk must contain the panic instead of letting it
// unwind across the C ABI.

#[repr(C)]
pub struct PanicWidget {
    pub value: i32,
}

impl Drop for PanicWidget {
    fn drop(&mut self) {
        panic!("AMC: panic in destroy must not cross the FFI boundary");
    }
}

#[no_mangle]
pub extern "C" fn panic_widget_make() -> *mut PanicWidget {
    Box::into_raw(Box::new(PanicWidget { value: 5 }))
}

#[no_mangle]
pub extern "C" fn panic_widget_value(widget: *const PanicWidget) -> i32 {
    if widget.is_null() {
        return 0;
    }
    unsafe { (*widget).value }
}

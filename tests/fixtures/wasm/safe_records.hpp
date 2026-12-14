#pragma once
#include <stdint.h>

// ABIX-STD optional layout, mirrored locally so the fixture has no include
// dependency. The classifier recognises the `abix_optional_` prefix.
struct abix_optional_i32 {
    uint32_t discriminant;
    uint32_t reserved;
    int32_t value;
};

struct Inner {
    int32_t a;
    int32_t b;
};

struct Outer {
    Inner inner;
    int32_t values[3];
    abix_optional_i32 maybe;
};

extern "C" int32_t wasm_outer_sum(Outer value);

#pragma once
#include <stdint.h>

// Minimal WASM-safe surface: one flat POD record and two functions.
struct HelloPoint {
    int32_t x;
    int32_t y;
};

extern "C" int32_t hello_add(int32_t lhs, int32_t rhs);
extern "C" HelloPoint hello_make_point(int32_t x, int32_t y);

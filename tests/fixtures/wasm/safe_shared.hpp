#pragma once
#include <stdint.h>

// Canonical shared-span descriptor. The bridge validates `generation` against
// its shared buffer table; the element type is fixed by the function contract.
struct abix_wasm_shared_span {
    uint32_t offset;
    uint32_t len;
    uint32_t flags;
    uint32_t generation;
};

extern "C" int32_t wasm_shared_sum(abix_wasm_shared_span span);

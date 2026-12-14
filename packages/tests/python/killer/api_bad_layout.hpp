#pragma once

#include <stdint.h>

struct KillerStats {
    uint64_t input_bytes;
    uint32_t output_bytes;
    uint64_t checksum;
};

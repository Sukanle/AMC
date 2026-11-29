#pragma once

#include <stdint.h>

#if defined(_WIN32)
#  define KILLER_API __declspec(dllexport)
#else
#  define KILLER_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

// A real record from the boundary. The generated ABI check asserts its size,
// alignment and field offsets; changing a field width must break the build.
struct KillerStats {
    uint32_t input_bytes;
    uint32_t output_bytes;
    uint64_t checksum;
};

KILLER_API uint32_t killer_crc32(const uint8_t *data, uint64_t length);
KILLER_API int32_t killer_compress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length);
KILLER_API int32_t killer_uncompress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length);
KILLER_API struct KillerStats killer_last_stats(void);

#ifdef __cplusplus
}
#endif

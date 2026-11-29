#include "api.hpp"

#include <string.h>
#include <zlib.h>

namespace {
KillerStats g_stats{};
}

extern "C" {

KILLER_API uint32_t killer_crc32(const uint8_t *data, uint64_t length) {
    const uint32_t value = static_cast<uint32_t>(crc32(0, data, static_cast<uInt>(length)));
    g_stats.checksum = value;
    return value;
}

KILLER_API int32_t killer_compress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length) {
    if (input == nullptr || output == nullptr || output_length == nullptr) return -1;
    uLongf written = static_cast<uLongf>(*output_length);
    const int status = compress2(output, &written, input, static_cast<uLong>(input_length), Z_BEST_COMPRESSION);
    *output_length = static_cast<uint64_t>(written);
    if (status == Z_OK) {
        g_stats.input_bytes = static_cast<uint32_t>(input_length);
        g_stats.output_bytes = static_cast<uint32_t>(written);
    }
    return status == Z_OK ? 0 : 1;
}

KILLER_API int32_t killer_uncompress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length) {
    if (input == nullptr || output == nullptr || output_length == nullptr) return -1;
    uLongf written = static_cast<uLongf>(*output_length);
    const int status = uncompress(output, &written, input, static_cast<uLong>(input_length));
    *output_length = static_cast<uint64_t>(written);
    return status == Z_OK ? 0 : 1;
}

KILLER_API KillerStats killer_last_stats(void) { return g_stats; }

}   // extern "C"

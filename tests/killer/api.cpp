#include "api.hpp"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

namespace {
KillerStats g_stats{};
}

extern "C" {

KILLER_API uint32_t killer_crc32(abix_span_u8 data) {
    const uint32_t value = static_cast<uint32_t>(crc32(0, data.data, static_cast<uInt>(data.len)));
    g_stats.checksum = value;
    return value;
}

KILLER_API int32_t killer_verify(abix_span_u8 data) {
    if (data.data == nullptr && data.len != 0) return -1;
    uLongf compressed_length = compressBound(static_cast<uLong>(data.len));
    auto *compressed = static_cast<uint8_t *>(malloc(compressed_length));
    auto *unpacked = static_cast<uint8_t *>(malloc(data.len == 0 ? 1 : data.len));
    if (compressed == nullptr || unpacked == nullptr) {
        free(compressed);
        free(unpacked);
        return -1;
    }
    const int compressed_status =
        compress2(compressed, &compressed_length, data.data, static_cast<uLong>(data.len), Z_BEST_COMPRESSION);
    uLongf unpacked_length = static_cast<uLongf>(data.len);
    const int unpack_status = uncompress(unpacked, &unpacked_length, compressed, compressed_length);
    int result = 0;
    if (compressed_status != Z_OK
        || unpack_status != Z_OK
        || unpacked_length != data.len
        || (data.len != 0 && memcmp(unpacked, data.data, data.len) != 0))
        result = 1;
    if (compressed_status == Z_OK) {
        g_stats.input_bytes = static_cast<uint32_t>(data.len);
        g_stats.output_bytes = static_cast<uint32_t>(compressed_length);
    }
    free(compressed);
    free(unpacked);
    return result;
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

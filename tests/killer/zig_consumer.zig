const std = @import("std");
const abi = @import("gen/amc_generated.zig");

pub fn main() !void {
    const input = [_]u8{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    const input_length: u64 = input.len;

    const input_view = abi.abix_span_u8{ .data = input[0..].ptr, .len = input_length };
    const crc = abi.killer_crc32(input_view);
    if (crc == 0) @panic("crc");
    if (abi.killer_verify(input_view) != 0) @panic("verify");

    var compressed: [128]u8 = undefined;
    var compressed_length: c_ulonglong = compressed.len;
    if (abi.killer_compress(input[0..].ptr, input_length, &compressed, &compressed_length) != 0) @panic("compress");
    if (compressed_length == 0 or compressed_length >= compressed.len) @panic("compressed length");

    var uncompressed: [128]u8 = undefined;
    var uncompressed_length: c_ulonglong = uncompressed.len;
    if (abi.killer_uncompress(&compressed, compressed_length, &uncompressed, &uncompressed_length) != 0) @panic("uncompress");
    if (uncompressed_length != input_length) @panic("uncompressed length");
    for (input, 0..) |value, index| {
        if (uncompressed[index] != value) @panic("round-trip");
    }

    const stats = abi.killer_last_stats();
    if (stats.input_bytes != input.len) @panic("stats input");
    if (stats.output_bytes != compressed_length) @panic("stats output");
    if (stats.checksum != crc) @panic("stats checksum");

    std.debug.print("killer zig: OK (crc={d}, {d} -> {d} bytes)\n", .{ crc, input_length, compressed_length });
}

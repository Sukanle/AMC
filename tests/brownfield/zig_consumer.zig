// No zlib.h here either. `amc_generated.zig` is the whole foreign surface.
const std = @import("std");
const abi = @import("gen/zig/amc_generated.zig");

pub fn main() !void {
    const input = [_]u8{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    const input_length: c_ulonglong = input.len;

    const bound = abi.compressBound(input_length);
    var packed_bytes: [128]u8 = undefined;
    var packed_length: c_ulonglong = bound;
    if (abi.compress2(&packed_bytes, &packed_length, &input, input_length, 9) != 0) @panic("compress2");

    var unpacked: [128]u8 = undefined;
    var unpacked_length: c_ulonglong = unpacked.len;
    if (abi.uncompress(&unpacked, &unpacked_length, &packed_bytes, packed_length) != 0) @panic("uncompress");
    if (unpacked_length != input_length) @panic("uncompressed length");
    for (input, 0..) |value, index| {
        if (unpacked[index] != value) @panic("round-trip");
    }

    const crc = abi.crc32(0, &input, @intCast(input.len));
    if (crc == 0) @panic("crc");

    std.debug.print("brownfield zig: OK (crc={d}, {d} -> {d} bytes)\n", .{ crc, input_length, packed_length });
}

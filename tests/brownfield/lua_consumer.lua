-- LuaJIT consumer for the system libz.so. The cdef, the layout guard and the
-- symbol check come from `amc generate -l lua --lua-ffi`; this file declares
-- no C types and never includes zlib.h.
--
--   luajit lua_consumer.lua <amc_lua_ffi.lua> <libz.so>
local ffi = require("ffi")

local amc = dofile(arg[1])
local lib = amc.load(arg[2])

local input_length = 10
local input = ffi.new("uint8_t[10]", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10)

local bound = lib.compressBound(input_length)
local packed = ffi.new("uint8_t[128]")
local packed_length = ffi.new("uint64_t[1]", 128)
assert(lib.compress2(packed, packed_length, input, input_length, 9) == 0, "compress2")
assert(packed_length[0] > 0 and packed_length[0] < 128, "compressed length")

local unpacked = ffi.new("uint8_t[128]")
local unpacked_length = ffi.new("uint64_t[1]", 128)
assert(lib.uncompress(unpacked, unpacked_length, packed, packed_length[0]) == 0, "uncompress")
assert(unpacked_length[0] == input_length, "uncompressed length")
for i = 0, input_length - 1 do
    assert(unpacked[i] == input[i], "round-trip")
end

local crc = lib.crc32(0, input, input_length)
assert(crc ~= 0, "crc")

print(string.format("brownfield lua: OK (crc=%d, %d -> %d bytes)", tonumber(crc), input_length, tonumber(packed_length[0])))

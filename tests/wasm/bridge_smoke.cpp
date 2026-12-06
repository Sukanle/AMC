// Host-side smoke for the generated runtime-agnostic WASM bridge core.
//
// Compiled by tests/cli/wasm_bridge_test.py against the generated
// `amc_wasm_bridge.h` / `amc_wasm_bridge.cpp` for tests/fixtures/wasm/safe.
#include "amc_wasm_bridge.h"
#include "amc_wasm_runtime.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

class FakeMemory final : public amc_wasm::Memory {
public:
    std::vector<uint8_t> bytes = std::vector<uint8_t>(4'096, 0);

    bool read(uint32_t ptr, uint32_t len, std::vector<uint8_t> &out) override {
        if (static_cast<uint64_t>(ptr) + len > bytes.size()) return false;
        out.assign(bytes.begin() + ptr, bytes.begin() + ptr + len);
        return true;
    }

    bool write(uint32_t ptr, const uint8_t *data, uint32_t len) override {
        if (static_cast<uint64_t>(ptr) + len > bytes.size()) return false;
        std::memcpy(bytes.data() + ptr, data, len);
        return true;
    }

    bool write_u32(uint32_t ptr, uint32_t value) override {
        return write(ptr, reinterpret_cast<const uint8_t *>(&value), 4);
    }

    int32_t get_i32(uint32_t ptr) const {
        int32_t value = 0;
        std::memcpy(&value, bytes.data() + ptr, 4);
        return value;
    }

    uint32_t get_u32(uint32_t ptr) const {
        uint32_t value = 0;
        std::memcpy(&value, bytes.data() + ptr, 4);
        return value;
    }

    void set_i32(uint32_t ptr, int32_t value) { std::memcpy(bytes.data() + ptr, &value, 4); }
};

int dispatch(void *, uint32_t function_id, const uint8_t *input, size_t input_size, std::vector<uint8_t> &output,
    amc_wasm::Error &error) {
    const auto read_i32 = [&](size_t offset) {
        int32_t value = 0;
        std::memcpy(&value, input + offset, 4);
        return value;
    };
    const auto put_i32 = [&](int32_t value) {
        uint8_t bytes[4];
        std::memcpy(bytes, &value, 4);
        output.insert(output.end(), bytes, bytes + 4);
    };
    if (function_id == amc_wasm::kFuncWASM_ADD) {
        if (input_size != 8) return amc_wasm::kInvalidArgument;
        const int32_t lhs = read_i32(0);
        const int32_t rhs = read_i32(4);
        if (lhs < 0) {
            error = amc_wasm::Error{0x1003000000000001ULL, 7, 0};
            return 1;
        }
        put_i32(lhs + rhs);
        return 0;
    }
    if (function_id == amc_wasm::kFuncWASM_MAKE_POINT) {
        if (input_size != 8) return amc_wasm::kInvalidArgument;
        put_i32(read_i32(0));
        put_i32(read_i32(4));
        return 0;
    }
    return amc_wasm::kInvalidArgument;
}

}   // namespace

int main() {
    int failures = 0;
    const auto check = [&](bool condition, const char *message) {
        if (!condition) {
            std::printf("FAIL: %s\n", message);
            ++failures;
        }
    };

    amc_wasm::HostApi api;
    api.dispatch = dispatch;
    amc_wasm::Bridge bridge(api, {"world.read"});
    bridge.add_capability("world.read");
    check(bridge.has_capability("world.read"), "capability present");
    check(!bridge.has_capability("world.write"), "capability absent");

    uint64_t owner = 0;
    const uint64_t handle = bridge.create_handle(0x1234, 1);
    check(handle != 0, "handle is non-zero");
    check(bridge.use_handle(handle, 1, owner) && owner == 0x1234, "handle use");
    check(!bridge.use_handle(handle, 2, owner), "handle capability mask");
    check(!bridge.use_handle(handle ^ (1ULL << 32), 1, owner), "forged generation");
    check(bridge.release_handle(handle), "release");
    check(!bridge.use_handle(handle, 1, owner), "stale handle");
    check(!bridge.release_handle(handle), "double release");
    (void)bridge.create_handle(0x5678, 1);
    check(!bridge.use_handle(handle, 1, owner), "stale generation after slot reuse");

    FakeMemory memory;
    amc_wasm::GuestAbi abi(memory, bridge);
    memory.set_i32(64, 2);
    memory.set_i32(68, 3);
    int status = abi.call(amc_wasm::kFuncWASM_ADD, 64, 8, 128, 64, 200, 256);
    check(status == 0, "call add succeeds");
    check(memory.get_i32(128) == 5, "add result");
    check(memory.get_u32(200) == 4, "output length");

    memory.set_i32(64, -1);
    memory.set_i32(68, 0);
    status = abi.call(amc_wasm::kFuncWASM_ADD, 64, 8, 128, 64, 200, 256);
    check(status == 1, "error status");
    check(memory.get_u32(200) == 0, "no output on error");
    check(memory.get_u32(256) == 1, "error domain low word");
    check(memory.get_i32(264) == 7, "error value");

    memory.set_i32(64, 2);
    memory.set_i32(68, 3);
    status = abi.call(amc_wasm::kFuncWASM_ADD, 64, 8, 128, 2, 200, 256);
    check(status == amc_wasm::kBufferTooSmall, "buffer too small");

    status = abi.call(amc_wasm::kFuncWASM_ADD, 4'090, 8, 128, 64, 200, 256);
    check(status != 0, "invalid input offset");

    amc_wasm::Bridge denied(api, {"world.write"});
    denied.add_capability("world.read");
    FakeMemory denied_memory;
    denied_memory.set_i32(64, 2);
    denied_memory.set_i32(68, 3);
    amc_wasm::GuestAbi denied_abi(denied_memory, denied);
    status = denied_abi.call(amc_wasm::kFuncWASM_ADD, 64, 8, 128, 64, 200, 256);
    check(status == amc_wasm::kCapabilityDenied, "required capability denies the call");

    const uint64_t released = bridge.create_handle(1, 1);
    check(abi.release(released) == 0, "release import");
    check(abi.release(released) == amc_wasm::kInvalidHandle, "release import is stale");

    const char allowed[] = "world.read";
    memory.write(512, reinterpret_cast<const uint8_t *>(allowed), sizeof(allowed) - 1);
    check(abi.capability(512, sizeof(allowed) - 1) == 0, "capability import allow");
    const char denied_capability[] = "world.write";
    memory.write(512, reinterpret_cast<const uint8_t *>(denied_capability), sizeof(denied_capability) - 1);
    check(abi.capability(512, sizeof(denied_capability) - 1) != 0, "capability import deny");

    if (failures != 0) {
        std::printf("bridge smoke: %d failure(s)\n", failures);
        return 1;
    }

    constexpr int iterations = 100'000;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < iterations; ++i) {
        memory.set_i32(64, 2);
        memory.set_i32(68, 3);
        (void)abi.call(amc_wasm::kFuncWASM_ADD, 64, 8, 128, 64, 200, 256);
    }
    const auto elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    std::printf("bridge smoke: ok (%.3f us/call, %d iterations)\n", elapsed / iterations, iterations);
    return 0;
}

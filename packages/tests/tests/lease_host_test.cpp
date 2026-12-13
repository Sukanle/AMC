/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
// Host-side lifecycle gate. The pin/unpin hooks deliberately call back into the
// registry: acquire/release/find must not hold a Host lock while ABIX invokes a
// loader hook, and unregister must not erase a control that a snapshot or an
// in-flight acquire still references.
import mcpplibs.mtest;

using mcpplibs::mtest::fail;


import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.error;
import skl.abix.utils;

#include "SKL/ABIX/CABI/CAPI.h"
#include <cstdint>
#include <memory>
#include <format>
#include <print>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace {

using skl::abix::poly::INVALID_MODULE_INSTANCE;
using skl::abix::poly::ModuleControl;


void check(bool condition, const char *message) {
    if (!condition) fail(message);
}

// Hooks only receive the ModuleControl, so each test publishes the registry
// handles it wants the hook to re-enter through these globals. The tests run
// one at a time.
skl::amc::support::LeaseRegistry *g_host = nullptr;
abix_lease_registry *g_registry = nullptr;
abix_lease g_other_lease = ABIX_LEASE_INVALID;
std::atomic<bool> g_pin_entered{false};
std::atomic<bool> g_pin_release{false};
std::atomic<bool> g_pin_result{true};
std::atomic<int> g_nested_acquire_status{ABIX_SUCCESS};
std::atomic<bool> g_nested_find_ok{false};
std::atomic<bool> g_nested_release_ok{false};
std::atomic<uint32_t> g_unpin_count{0};

void reset_hooks() {
    g_host = nullptr;
    g_registry = nullptr;
    g_other_lease = ABIX_LEASE_INVALID;
    g_pin_entered.store(false, std::memory_order_relaxed);
    g_pin_release.store(false, std::memory_order_relaxed);
    g_pin_result.store(true, std::memory_order_relaxed);
    g_nested_acquire_status.store(ABIX_SUCCESS, std::memory_order_relaxed);
    g_nested_find_ok.store(false, std::memory_order_relaxed);
    g_nested_release_ok.store(false, std::memory_order_relaxed);
    g_unpin_count.store(0, std::memory_order_relaxed);
}

bool blocking_pin(ModuleControl &) {
    g_pin_entered.store(true, std::memory_order_release);
    while (!g_pin_release.load(std::memory_order_acquire))
        std::this_thread::yield();
    return g_pin_result.load(std::memory_order_relaxed);
}

void noop_unpin(ModuleControl &) {}

void counting_unpin(ModuleControl &) { g_unpin_count.fetch_add(1, std::memory_order_relaxed); }

bool reentrant_pin(ModuleControl &control) {
    abix_lease nested = ABIX_LEASE_INVALID;
    g_nested_acquire_status.store(g_host->acquire(g_registry, control.id, &nested), std::memory_order_relaxed);
    g_nested_find_ok.store(g_host->find_module(control.id) != nullptr, std::memory_order_relaxed);
    // Release a token that belongs to a different module. This exercises the
    // registry lock in release while the pin hook is on the stack.
    g_host->release(g_registry, g_other_lease);
    g_nested_release_ok.store(true, std::memory_order_relaxed);
    return true;
}

void reentrant_unpin(ModuleControl &control) {
    g_unpin_count.fetch_add(1, std::memory_order_relaxed);
    abix_lease nested = ABIX_LEASE_INVALID;
    g_nested_acquire_status.store(g_host->acquire(g_registry, control.id, &nested), std::memory_order_relaxed);
    g_nested_find_ok.store(g_host->find_module(control.id) != nullptr, std::memory_order_relaxed);
    // Unknown but non-zero: release takes the registry lock before discovering
    // that there is nothing to detach.
    g_host->release(g_registry, UINT64_C(0X5EED));
    g_nested_release_ok.store(true, std::memory_order_relaxed);
}

bool wait_for_pin_entry() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!g_pin_entered.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::yield();
    }
    return true;
}

abix_lease_registry *make_registry(skl::amc::support::LeaseRegistry &host) {
    abix_lease_registry *registry = nullptr;
    check(host.create_registry(&registry) == ABIX_SUCCESS, "registry created");
    return registry;
}

void register_module(skl::amc::support::LeaseRegistry &host, ModuleControl &control, const char *name) {
    control.name = name;
    check(host.register_module(control) == ABIX_SUCCESS, "module registered");
}

void pin_can_reenter_host() {
    using skl::abix::poly::module_lease_count;

    reset_hooks();
    skl::amc::support::LeaseRegistry host;
    abix_lease_registry *registry = make_registry(host);
    ModuleControl other;
    register_module(host, other, "pin-other");
    abix_lease other_lease = ABIX_LEASE_INVALID;
    check(host.acquire(registry, other.id, &other_lease) == ABIX_SUCCESS, "other lease acquired");

    ModuleControl control;
    control.name = "pin-reentry";
    control.pin = &reentrant_pin;
    control.unpin = &noop_unpin;
    register_module(host, control, "pin-reentry");

    g_host = &host;
    g_registry = registry;
    g_other_lease = other_lease;

    abix_lease lease = ABIX_LEASE_INVALID;
    check(host.acquire(registry, control.id, &lease) == ABIX_SUCCESS, "outer acquire succeeds");
    check(g_nested_acquire_status.load() == ABIX_ERROR_UNLOADING,
        "re-entrant acquire fails closed instead of deadlocking");
    check(g_nested_find_ok.load(), "find_module works from the pin hook");
    check(g_nested_release_ok.load(), "release works from the pin hook");
    check(module_lease_count(other) == 0, "pin hook released the other module lease");
    check(module_lease_count(control) == 1, "outer lease is committed");

    host.release(registry, lease);
    check(module_lease_count(control) == 0, "outer lease released");
    check(host.unregister_module(control.id) == ABIX_SUCCESS, "control unregistered");
    check(host.unregister_module(other.id) == ABIX_SUCCESS, "other unregistered");
    check(host.destroy_registry(registry) == ABIX_SUCCESS, "registry destroyed");
}

void unpin_can_reenter_host() {
    using skl::abix::poly::module_lease_count;

    reset_hooks();
    skl::amc::support::LeaseRegistry host;
    abix_lease_registry *registry = make_registry(host);
    ModuleControl control;
    control.name = "unpin-reentry";
    control.pin = [](ModuleControl &) { return true; };
    control.unpin = &reentrant_unpin;
    register_module(host, control, "unpin-reentry");

    g_host = &host;
    g_registry = registry;

    abix_lease lease = ABIX_LEASE_INVALID;
    check(host.acquire(registry, control.id, &lease) == ABIX_SUCCESS, "acquire before unpin");
    host.release(registry, lease);

    check(g_unpin_count.load() == 1, "unpin hook ran once");
    check(g_nested_acquire_status.load() == ABIX_ERROR_UNLOADING, "re-entrant acquire during unpin fails closed");
    check(g_nested_find_ok.load(), "find_module works from the unpin hook");
    check(g_nested_release_ok.load(), "release works from the unpin hook");
    check(module_lease_count(control) == 0, "lease is gone after unpin");

    check(host.unregister_module(control.id) == ABIX_SUCCESS, "control unregistered after unpin");
    check(host.destroy_registry(registry) == ABIX_SUCCESS, "registry destroyed");
}

void unregister_busy_during_pin() {
    using skl::abix::poly::module_is_idle;
    using skl::abix::poly::module_lease_count;

    reset_hooks();
    skl::amc::support::LeaseRegistry host;
    abix_lease_registry *registry = make_registry(host);
    ModuleControl control;
    control.name = "blocked-pin";
    control.pin = &blocking_pin;
    control.unpin = &counting_unpin;
    register_module(host, control, "blocked-pin");

    std::atomic<int> status{ABIX_ERROR_INVALID};
    std::thread acquirer([&] {
        abix_lease lease = ABIX_LEASE_INVALID;
        status.store(host.acquire(registry, control.id, &lease), std::memory_order_relaxed);
    });
    check(wait_for_pin_entry(), "pin hook started");

    check(module_lease_count(control) == 0, "no lease is committed while the pin runs");
    check(!module_is_idle(control), "a running pin is not idle");
    check(host.unregister_module(control.id) == ABIX_ERROR_BUSY, "unregister refuses a running pin");
    check(host.find_module(control.id) != nullptr, "module stays registered after a busy unregister");

    g_pin_release.store(true, std::memory_order_release);
    acquirer.join();
    // The busy unregister already moved the module to draining, so the acquire
    // that was inside the pin must not be admitted; it drops the pin and fails.
    check(status.load() == ABIX_ERROR_UNLOADING, "acquire is rejected once the module drains");
    check(g_unpin_count.load() == 1, "the rejected acquire drops the pin it took");
    check(module_is_idle(control), "the module is idle once the pin settles");
    check(host.unregister_module(control.id) == ABIX_SUCCESS, "unregister succeeds after the pin settles");
    check(host.find_module(control.id) == nullptr, "module is removed after unregister");
    check(host.destroy_registry(registry) == ABIX_SUCCESS, "registry destroyed");
}

void registry_closing_during_pin() {
    using skl::abix::poly::module_lease_count;

    reset_hooks();
    skl::amc::support::LeaseRegistry host;
    abix_lease_registry *registry = make_registry(host);
    ModuleControl control;
    control.name = "closing-pin";
    control.pin = &blocking_pin;
    control.unpin = &counting_unpin;
    register_module(host, control, "closing-pin");

    std::atomic<int> status{ABIX_SUCCESS};
    std::thread acquirer([&] {
        abix_lease lease = ABIX_LEASE_INVALID;
        status.store(host.acquire(registry, control.id, &lease), std::memory_order_relaxed);
    });
    check(wait_for_pin_entry(), "pin hook started");

    // There is no committed lease yet, so the registry can close while the pin
    // hook is still running. The acquire must notice that on commit and give the
    // lease back outside every Host lock.
    check(host.destroy_registry(registry) == ABIX_SUCCESS, "destroy succeeds during a pin");
    g_pin_release.store(true, std::memory_order_release);
    acquirer.join();

    check(status.load() == ABIX_ERROR_UNLOADING, "acquire that raced closing is rejected");
    check(module_lease_count(control) == 0, "rejected acquire leaves no lease");
    check(g_unpin_count.load() == 1, "rejected acquire released the pin");
    check(host.unregister_module(control.id) == ABIX_SUCCESS, "module can still be unregistered");
}

void pin_failure_rejects_concurrent_acquires() {
    using skl::abix::poly::module_lease_count;

    reset_hooks();
    g_pin_result.store(false, std::memory_order_relaxed);
    skl::amc::support::LeaseRegistry host;
    abix_lease_registry *registry = make_registry(host);
    ModuleControl control;
    control.name = "failed-pin";
    control.pin = &blocking_pin;
    control.unpin = &counting_unpin;
    register_module(host, control, "failed-pin");

    std::atomic<int> outer_status{ABIX_SUCCESS};
    std::thread outer([&] {
        abix_lease lease = ABIX_LEASE_INVALID;
        outer_status.store(host.acquire(registry, control.id, &lease), std::memory_order_relaxed);
    });
    check(wait_for_pin_entry(), "failing pin hook started");

    constexpr int racers = 8;
    std::atomic<int> nested_failures{0};
    std::vector<std::thread> threads;
    threads.reserve(racers);
    for (int i = 0; i < racers; ++i) {
        threads.emplace_back([&] {
            abix_lease lease = ABIX_LEASE_INVALID;
            const abix_status result = host.acquire(registry, control.id, &lease);
            if (result == ABIX_ERROR_UNLOADING && lease == ABIX_LEASE_INVALID)
                nested_failures.fetch_add(1, std::memory_order_relaxed);
        });
    }
    for (std::thread &thread : threads)
        thread.join();
    check(nested_failures.load() == racers, "racing acquires fail closed during a pin");

    g_pin_release.store(true, std::memory_order_release);
    outer.join();
    check(outer_status.load() == ABIX_ERROR_UNLOADING, "failed pin rejects the outer acquire");
    check(module_lease_count(control) == 0, "failed pin leaves no lease");
    check(g_unpin_count.load() == 0, "a failed pin has nothing to unpin");

    abix_lease late = ABIX_LEASE_INVALID;
    check(host.acquire(registry, control.id, &late) == ABIX_ERROR_UNLOADING, "the failed pin status is sticky");
    check(host.unregister_module(control.id) == ABIX_SUCCESS, "a failed-pin module is unloadable");
    check(host.destroy_registry(registry) == ABIX_SUCCESS, "registry destroyed");
}

void find_snapshot_blocks_unregister() {
    reset_hooks();
    skl::amc::support::LeaseRegistry host;
    ModuleControl control;
    register_module(host, control, "snapshot");

    std::shared_ptr<ModuleControl> snapshot = host.find_module(control.id);
    check(snapshot != nullptr, "find_module returns a snapshot");
    check(snapshot.get() == &control, "the snapshot aliases the registered control");

    check(host.unregister_module(control.id) == ABIX_ERROR_BUSY, "a live snapshot keeps the control alive");
    check(host.find_module(control.id) != nullptr, "module stays registered while the snapshot is held");

    snapshot.reset();
    check(host.unregister_module(control.id) == ABIX_SUCCESS, "unregister succeeds after the snapshot is dropped");
    check(host.find_module(control.id) == nullptr, "module is gone after unregister");
}

}   // namespace

mcpplibs::mtest::UTest lease_host_test{"lease_host_test", [] {
                                           pin_can_reenter_host();
                                           unpin_can_reenter_host();
                                           unregister_busy_during_pin();
                                           registry_closing_during_pin();
                                           pin_failure_rejects_concurrent_acquires();
                                           find_snapshot_blocks_unregister();

                                           std::print("amc-lease-host-test: all checks passed\n");
                                       }};

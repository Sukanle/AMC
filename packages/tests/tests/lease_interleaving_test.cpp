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
// Lease/module concurrency gate.
//
// Two complementary checks:
//   1. the state x event table is exercised cell by cell (loading/active/
//      draining/unloaded, pin idle/pinning/pinned/unpinning/failed, lease
//      0->1, n->n+1, 1->0, underflow);
//   2. a Loom-style cooperative interleaver replays every ordering of a fixed
//      3-thread x 5-event module program and a 3-thread x 4-event registry
//      program against the real ModuleControl/ModuleTable/LeaseRegistry code.
//
// The interleaver runs the actual operations one at a time, so it explores
// operation-boundary interleavings rather than instruction-level races. Build
// with -DAMC_TSAN=ON (or run tools/run_tsan_lease.py) to cover the latter:
// LeaseRegistry.cpp and the ABIX inline state machine are then instrumented.
import mcpplibs.mtest;

using mcpplibs::mtest::fail;


import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.error;
import skl.abix.utils;

#include "SKL/ABIX/CABI/CAPI.h"
#include <cstdint>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

using skl::abix::poly::ModuleControl;
using skl::abix::poly::ModuleState;
using skl::abix::poly::ModuleStatus;
using skl::abix::poly::ModuleTable;
using skl::amc::support::LeaseRegistry;


void check(bool condition, const char *message) {
    if (!condition) fail(message);
}

std::atomic<int> g_pins{0};
std::atomic<int> g_unpins{0};

bool counting_pin(ModuleControl &) {
    g_pins.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void counting_unpin(ModuleControl &) { g_unpins.fetch_add(1, std::memory_order_relaxed); }

void reset_hooks() {
    g_pins.store(0, std::memory_order_relaxed);
    g_unpins.store(0, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// State x event table.
// ---------------------------------------------------------------------------

void transition_table() {
    reset_hooks();
    ModuleControl control;
    control.name = "transition-table";
    control.pin = &counting_pin;
    control.unpin = &counting_unpin;

    check(skl::abix::poly::module_state(control) == ModuleState::LOADING, "initial state is loading");
    check(!skl::abix::poly::try_acquire_lease(control), "acquire from loading is rejected");
    check(!skl::abix::poly::begin_unload(control), "begin_unload from loading is rejected");
    check(g_pins.load() == 0, "a rejected loading acquire does not pin");

    check(skl::abix::poly::activate_module(control), "activate: loading -> active");
    check(!skl::abix::poly::activate_module(control), "activate is not idempotent");
    check(skl::abix::poly::module_state(control) == ModuleState::ACTIVE, "state is active after activate");
    check(skl::abix::poly::module_is_idle(control), "an active module with no lease is idle");

    check(skl::abix::poly::try_acquire_lease(control), "acquire n=0 -> 1");
    check(skl::abix::poly::module_lease_count(control) == 1, "lease count is 1");
    check(g_pins.load() == 1 && g_unpins.load() == 0, "0 -> 1 runs pin once");
    check(!skl::abix::poly::module_is_idle(control), "a leased module is not idle");

    check(skl::abix::poly::try_acquire_lease(control), "acquire n=1 -> 2");
    check(skl::abix::poly::module_lease_count(control) == 2, "lease count is 2");
    check(g_pins.load() == 1, "n -> n+1 does not pin again");

    check(skl::abix::poly::release_lease(control), "release n=2 -> 1");
    check(skl::abix::poly::module_lease_count(control) == 1, "lease count is 1 after release");
    check(g_unpins.load() == 0, "n -> n-1 does not unpin");
    check(skl::abix::poly::release_lease(control), "release n=1 -> 0");
    check(skl::abix::poly::module_lease_count(control) == 0, "lease count is 0");
    check(g_unpins.load() == 1, "1 -> 0 runs unpin once");
    check(skl::abix::poly::module_is_idle(control), "module is idle after the last release");
    check(!skl::abix::poly::release_lease(control), "release at 0 is rejected");
    check(skl::abix::poly::module_lease_count(control) == 0, "underflow leaves the count at 0");

    check(skl::abix::poly::begin_unload(control), "begin_unload: active -> draining");
    check(skl::abix::poly::module_state(control) == ModuleState::DRAINING, "state is draining");
    check(!skl::abix::poly::try_acquire_lease(control), "acquire from draining is rejected");
    check(skl::abix::poly::begin_unload(control), "begin_unload is idempotent while draining");

    skl::abix::poly::mark_unloaded(control);
    check(skl::abix::poly::module_state(control) == ModuleState::UNLOADED, "state is unloaded");
    check(!skl::abix::poly::try_acquire_lease(control), "acquire from unloaded is rejected");
    check(skl::abix::poly::begin_unload(control), "begin_unload is idempotent while unloaded");
}

void pin_failure_table() {
    reset_hooks();
    ModuleControl control;
    control.name = "pin-failure";
    control.pin = [](ModuleControl &) { return false; };
    control.unpin = &counting_unpin;

    check(skl::abix::poly::activate_module(control), "activate pin-failure module");
    check(!skl::abix::poly::try_acquire_lease(control), "failed pin rejects the acquire");
    check(skl::abix::poly::module_lease_count(control) == 0, "failed pin leaves no lease");
    check(!skl::abix::poly::try_acquire_lease(control), "pin failure is sticky");
    check(skl::abix::poly::module_is_idle(control), "a failed pin is idle");
    check(skl::abix::poly::begin_unload(control), "a failed-pin module can drain");
    skl::abix::poly::mark_unloaded(control);
    check(skl::abix::poly::module_state(control) == ModuleState::UNLOADED, "failed-pin module unloads");
}

std::atomic<bool> g_reentry_allowed{true};

bool reentrant_pin(ModuleControl &control) {
    g_reentry_allowed.store(skl::abix::poly::try_acquire_lease(control), std::memory_order_relaxed);
    return true;
}

void reentrant_unpin(ModuleControl &control) {
    g_reentry_allowed.store(skl::abix::poly::try_acquire_lease(control), std::memory_order_relaxed);
}

void reentrancy_table() {
    reset_hooks();
    g_reentry_allowed.store(true, std::memory_order_relaxed);
    ModuleControl control;
    control.name = "reentrancy";
    control.pin = &reentrant_pin;
    control.unpin = &reentrant_unpin;

    check(skl::abix::poly::activate_module(control), "activate reentrancy module");
    check(skl::abix::poly::try_acquire_lease(control), "outer acquire succeeds");
    check(!g_reentry_allowed.load(std::memory_order_relaxed), "acquire during pinning fails closed");
    check(skl::abix::poly::module_lease_count(control) == 1, "re-entrant acquire adds no lease");

    g_reentry_allowed.store(true, std::memory_order_relaxed);
    check(skl::abix::poly::release_lease(control), "release after reentrancy");
    check(!g_reentry_allowed.load(std::memory_order_relaxed), "acquire during unpinning fails closed");
    check(skl::abix::poly::module_lease_count(control) == 0, "release leaves no lease");
}

void module_table_table() {
    ModuleTable table;
    ModuleControl control;
    control.name = "module-table";
    check(table.register_module(control) == ModuleStatus::OK, "register module");
    check(control.id != skl::abix::poly::INVALID_MODULE_INSTANCE, "register assigns an id");
    check(table.register_module(control) == ModuleStatus::ALREADY_REGISTERED, "re-register is already_registered");

    ModuleControl duplicate;
    duplicate.name = "module-table-duplicate";
    duplicate.id = control.id;
    check(table.register_module(duplicate) == ModuleStatus::INVALID_ID, "duplicate id is invalid_id");

    check(table.find_module(control.id) == &control, "find_module returns the control");
    auto reservation = table.reserve(control.id);
    check(static_cast<bool>(reservation), "reserve succeeds");
    check(table.unregister_module(control.id) == ModuleStatus::BUSY, "reservation makes unregister busy");
    reservation.reset();
    check(table.unregister_module(control.id) == ModuleStatus::OK, "unregister after the reservation");
    check(table.unregister_module(control.id) == ModuleStatus::NOT_REGISTERED, "second unregister is not_registered");
    check(table.find_module(control.id) == nullptr, "find_module after unregister is null");
    check(table.module_count() == 0, "table is empty");
}

void registry_table() {
    reset_hooks();
    LeaseRegistry host;
    ModuleControl control;
    control.name = "registry-table";
    check(host.register_module(control) == ABIX_SUCCESS, "register registry module");

    abix_lease_registry *registry = nullptr;
    check(host.create_registry(&registry) == ABIX_SUCCESS, "create registry");
    check(host.destroy_registry(registry) == ABIX_SUCCESS, "destroy empty registry");
    check(host.destroy_registry(registry) == ABIX_ERROR_INVALID, "double destroy is invalid");

    abix_lease_registry *second = nullptr;
    check(host.create_registry(&second) == ABIX_SUCCESS, "create second registry");
    abix_lease lease = ABIX_LEASE_INVALID;
    check(host.acquire(second, control.id, &lease) == ABIX_SUCCESS, "acquire through registry");
    check(lease != ABIX_LEASE_INVALID, "acquire returns a token");
    check(host.destroy_registry(second) == ABIX_ERROR_BUSY, "destroy with a live lease is busy");

    abix_lease rejected = ABIX_LEASE_INVALID;
    check(host.acquire(second, control.id, &rejected) == ABIX_ERROR_UNLOADING, "acquire after CLOSING is rejected");
    check(rejected == ABIX_LEASE_INVALID, "rejected acquire leaves no token");
    host.release(second, lease);
    check(host.destroy_registry(second) == ABIX_SUCCESS, "destroy after release");
    check(skl::abix::poly::module_lease_count(control) == 0, "registry releases the module lease");

    auto snapshot = host.find_module(control.id);
    check(static_cast<bool>(snapshot), "find_module returns a snapshot");
    check(host.unregister_module(control.id) == ABIX_ERROR_BUSY, "snapshot blocks unregister");
    snapshot.reset();
    check(host.unregister_module(control.id) == ABIX_SUCCESS, "unregister after snapshot");
}

// ---------------------------------------------------------------------------
// Cooperative exhaustive interleaving.
// ---------------------------------------------------------------------------

struct Failure {
    bool failed = false;
    std::string message;
    std::string schedule;
};

std::string schedule_text(const std::vector<int> &order) {
    std::string text;
    text.reserve(order.size());
    for (int thread : order)
        text.push_back(static_cast<char>('0' + thread));
    return text;
}

void fail(Failure &failure, const std::string &message, const std::vector<int> &order, size_t step) {
    if (failure.failed) return;
    failure.failed = true;
    failure.message = message;
    failure.schedule = schedule_text(order) + " (step " + std::to_string(step) + ")";
}

enum class ModuleEvent {
    acquire,
    release,
    reserve,
    drop,
    unregister,
    wait_idle
};

// 3 threads x 5 events. Every ordering is replayed against a fresh module.
constexpr std::array<std::array<ModuleEvent, 5>, 3> kModuleProgram{
    {
     {{ModuleEvent::acquire, ModuleEvent::release, ModuleEvent::reserve, ModuleEvent::drop,
            ModuleEvent::unregister}},
     {{ModuleEvent::acquire, ModuleEvent::unregister, ModuleEvent::release, ModuleEvent::acquire,
            ModuleEvent::release}},
     {{ModuleEvent::reserve, ModuleEvent::acquire, ModuleEvent::drop, ModuleEvent::unregister,
            ModuleEvent::wait_idle}},
     }
};

struct ThreadState {
    int leases = 0;
    ModuleTable::Reservation reservation;
};

bool replay_module(const std::vector<int> &order, Failure &failure) {
    reset_hooks();
    ModuleControl control;
    control.name = "interleave-module";
    control.pin = &counting_pin;
    control.unpin = &counting_unpin;
    ModuleTable table;
    if (table.register_module(control) != ModuleStatus::OK) {
        fail(failure, "register_module failed", order, 0);
        return false;
    }

    std::array<ThreadState, 3> threads;
    std::array<size_t, 3> next{};

    for (size_t step = 0; step < order.size(); ++step) {
        const auto thread = static_cast<size_t>(order[step]);
        const ModuleEvent event = kModuleProgram[thread][next[thread]++];
        ThreadState &state = threads[thread];
        const bool was_draining = skl::abix::poly::module_state(control) == ModuleState::DRAINING;
        const bool was_unloaded = skl::abix::poly::module_state(control) == ModuleState::UNLOADED;
        const int leases_before = state.leases;

        switch (event) {
            case ModuleEvent::acquire: {
                if (skl::abix::poly::try_acquire_lease(control)) ++state.leases;
                break;
            }
            case ModuleEvent::release: {
                if (state.leases > 0 && skl::abix::poly::release_lease(control)) --state.leases;
                break;
            }
            case ModuleEvent::reserve: {
                if (!state.reservation) state.reservation = table.reserve(control.id);
                break;
            }
            case ModuleEvent::drop:       state.reservation.reset(); break;
            case ModuleEvent::unregister: (void)table.unregister_module(control.id); break;
            case ModuleEvent::wait_idle:
                (void)skl::abix::poly::wait_for_idle(control, std::chrono::milliseconds(0));
                break;
        }

        int held = 0;
        for (const ThreadState &entry : threads)
            held += entry.leases;
        const uint32_t reported = skl::abix::poly::module_lease_count(control);
        if (reported != static_cast<uint32_t>(held)) {
            fail(failure, "module lease count diverged from the number of held tokens", order, step);
            return false;
        }
        if (skl::abix::poly::module_is_idle(control) != (held == 0)) {
            fail(failure, "module_is_idle disagrees with the held-token count", order, step);
            return false;
        }
        const int pins = g_pins.load(std::memory_order_relaxed);
        const int unpins = g_unpins.load(std::memory_order_relaxed);
        if ((held > 0 && pins != unpins + 1) || (held == 0 && pins != unpins)) {
            fail(failure, "pin/unpin calls are not balanced against the lease", order, step);
            return false;
        }
        if ((was_draining || was_unloaded) && state.leases > leases_before) {
            fail(failure, "a new lease was admitted after draining/unloading", order, step);
            return false;
        }
        if (was_unloaded && held != 0) {
            fail(failure, "an unloaded module still holds a lease", order, step);
            return false;
        }
    }

    for (ThreadState &state : threads) {
        while (state.leases > 0) {
            if (!skl::abix::poly::release_lease(control)) {
                fail(failure, "cleanup release failed", order, order.size());
                return false;
            }
            --state.leases;
        }
        state.reservation.reset();
    }
    if (table.module_count() != 0 && table.unregister_module(control.id) != ModuleStatus::OK) {
        fail(failure, "cleanup unregister failed", order, order.size());
        return false;
    }
    if (g_pins.load(std::memory_order_relaxed) != g_unpins.load(std::memory_order_relaxed)) {
        fail(failure, "cleanup left an unbalanced pin", order, order.size());
        return false;
    }
    return true;
}

enum class RegistryEvent {
    acquire,
    release,
    destroy
};

// 3 threads x 4 events: registry CLOSING/destroy races with acquire/release.
constexpr std::array<std::array<RegistryEvent, 4>, 3> kRegistryProgram{
    {
     {{RegistryEvent::acquire, RegistryEvent::release, RegistryEvent::acquire, RegistryEvent::destroy}},
     {{RegistryEvent::acquire, RegistryEvent::destroy, RegistryEvent::release, RegistryEvent::acquire}},
     {{RegistryEvent::destroy, RegistryEvent::acquire, RegistryEvent::release, RegistryEvent::acquire}},
     }
};

bool replay_registry(const std::vector<int> &order, Failure &failure) {
    LeaseRegistry host;
    ModuleControl control;
    control.name = "interleave-registry";
    if (host.register_module(control) != ABIX_SUCCESS) {
        fail(failure, "registry module registration failed", order, 0);
        return false;
    }
    abix_lease_registry *registry = nullptr;
    if (host.create_registry(&registry) != ABIX_SUCCESS) {
        fail(failure, "registry create failed", order, 0);
        return false;
    }

    std::array<std::vector<abix_lease>, 3> tokens;
    std::array<size_t, 3> next{};
    bool closing = false;
    bool destroyed = false;

    for (size_t step = 0; step < order.size(); ++step) {
        const auto thread = static_cast<size_t>(order[step]);
        const RegistryEvent event = kRegistryProgram[thread][next[thread]++];
        auto &thread_tokens = tokens[thread];

        switch (event) {
            case RegistryEvent::acquire: {
                abix_lease lease = ABIX_LEASE_INVALID;
                const abix_status status = host.acquire(registry, control.id, &lease);
                if (destroyed) {
                    if (status != ABIX_ERROR_UNLOADING || lease != ABIX_LEASE_INVALID) {
                        fail(failure, "acquire succeeded on a destroyed registry", order, step);
                        return false;
                    }
                } else if (closing) {
                    if (status != ABIX_ERROR_UNLOADING || lease != ABIX_LEASE_INVALID) {
                        fail(failure, "acquire succeeded on a closing registry", order, step);
                        return false;
                    }
                } else if (status == ABIX_SUCCESS) {
                    if (lease == ABIX_LEASE_INVALID) {
                        fail(failure, "successful acquire returned an invalid token", order, step);
                        return false;
                    }
                    thread_tokens.push_back(lease);
                }
                break;
            }
            case RegistryEvent::release: {
                if (thread_tokens.empty()) break;
                host.release(registry, thread_tokens.back());
                thread_tokens.pop_back();
                break;
            }
            case RegistryEvent::destroy: {
                const abix_status status = host.destroy_registry(registry);
                if (destroyed) {
                    if (status != ABIX_ERROR_INVALID) {
                        fail(failure, "second destroy did not report invalid", order, step);
                        return false;
                    }
                } else if (status == ABIX_SUCCESS) {
                    destroyed = true;
                    if (!tokens[0].empty() || !tokens[1].empty() || !tokens[2].empty()) {
                        fail(failure, "destroy succeeded with live tokens", order, step);
                        return false;
                    }
                } else if (status == ABIX_ERROR_BUSY) {
                    closing = true;
                } else {
                    fail(failure, "destroy returned an unexpected status", order, step);
                    return false;
                }
                break;
            }
        }

        size_t held = 0;
        for (const auto &entry : tokens)
            held += entry.size();
        if (skl::abix::poly::module_lease_count(control) != held) {
            fail(failure, "registry token table and module lease count diverged", order, step);
            return false;
        }
        if (destroyed && held != 0) {
            fail(failure, "destroyed registry retains a token", order, step);
            return false;
        }
    }

    for (auto &entry : tokens) {
        while (!entry.empty()) {
            host.release(registry, entry.back());
            entry.pop_back();
        }
    }
    if (!destroyed && host.destroy_registry(registry) != ABIX_SUCCESS) {
        fail(failure, "cleanup destroy failed", order, order.size());
        return false;
    }
    return true;
}

template<typename Replay>
uint64_t explore(size_t threads, size_t events, Replay replay, Failure &failure) {
    std::vector<int> order;
    std::vector<size_t> next(threads, 0);
    uint64_t schedules = 0;

    struct Walk {
        size_t threads;
        size_t events;
        std::vector<int> &order;
        std::vector<size_t> &next;
        uint64_t &schedules;
        Failure &failure;
        Replay &replay;

        void run() {
            if (failure.failed) return;
            if (order.size() == threads * events) {
                ++schedules;
                replay(order, failure);
                return;
            }
            for (size_t thread = 0; thread < threads; ++thread) {
                if (next[thread] == events) continue;
                ++next[thread];
                order.push_back(static_cast<int>(thread));
                run();
                order.pop_back();
                --next[thread];
                if (failure.failed) return;
            }
        }
    } walk{threads, events, order, next, schedules, failure, replay};

    walk.run();
    return schedules;
}

}   // namespace

mcpplibs::mtest::UTest lease_interleaving_test{
    "lease_interleaving_test", [] {
        transition_table();
        pin_failure_table();
        reentrancy_table();
        module_table_table();
        registry_table();

        Failure module_failure;
        const uint64_t module_schedules = explore(
            3, 5, [](const std::vector<int> &order, Failure &failure) { return replay_module(order, failure); },
            module_failure);
        if (module_failure.failed) {
            fail("interleaving failure: " + module_failure.message + " on schedule " + module_failure.schedule);
        }

        Failure registry_failure;
        const uint64_t registry_schedules = explore(
            3, 4, [](const std::vector<int> &order, Failure &failure) { return replay_registry(order, failure); },
            registry_failure);
        if (registry_failure.failed) {
            fail("registry interleaving failure: "
                 + registry_failure.message
                 + " on schedule "
                 + registry_failure.schedule);
        }

        std::printf("amc-lease-interleaving-test: %llu module schedules, %llu registry schedules\n",
            static_cast<unsigned long long>(module_schedules), static_cast<unsigned long long>(registry_schedules));
    }};

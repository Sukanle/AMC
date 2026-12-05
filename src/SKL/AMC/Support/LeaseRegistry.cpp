#include "SKL/AMC/Support/LeaseRegistry.h"

#include "SKL/ABIX/CABI/OwnerLease.h"
#include "SKL/ABIX/CABI/Runtime.h"
#include "SKL/ABIX/Runtime/ModuleId.h"

#include <memory>
#include <mutex>
#include <new>
#include <unordered_map>
#include <utility>

static_assert(ABIX_RUNTIME_ABI_VERSION == SKL_ABIX_VERSION_NUMBER(0, 3, 0), "AMC requires the ABIX runtime ABI 0.3.0");
static_assert(
    ABIX_OWNER_LEASE_ABI_VERSION == SKL_ABIX_VERSION_NUMBER(0, 2, 0), "AMC requires the ABIX owner/lease ABI 0.2.0");
#ifdef AMC_ABIX_LEASE_API_VERSION
static_assert(AMC_ABIX_LEASE_API_VERSION == ABIX_LEASE_API_VERSION,
    "AMC lease API facts must match the ABIX header (check lease_api.json)");
#endif

namespace skl::amc::support {

using skl::abix::poly::ModuleControl;
using skl::abix::poly::ModuleTable;
using skl::abix::poly::release_lease;
using skl::abix::poly::try_acquire_lease;

namespace {

// Maps the ABIX module status onto the lease C ABI status values.
abix_status to_lease_status(skl::abix::Status status) noexcept {
    if (status.ok()) return ABIX_SUCCESS;
    if (status == skl::abix::poly::ModuleStatus::not_registered) return ABIX_ERROR_NOT_FOUND;
    if (status == skl::abix::poly::ModuleStatus::busy) return ABIX_ERROR_BUSY;
    return ABIX_ERROR_INVALID;
}

// Ownership token for a `find_module` snapshot: it holds a module-table
// reservation, so `unregister_module` reports BUSY until the snapshot is
// dropped.
struct ModuleSnapshot {
    explicit ModuleSnapshot(ModuleTable::Reservation value) noexcept
        : reservation(std::move(value)) {}

    ModuleTable::Reservation reservation;
};

}   // namespace

// The C ABI type is opaque. A registry handle is a pointer to this Host-owned
// state; callers must never interpret it as anything else.
struct LeaseRegistry::Registry {
    bool closing = false;
    bool destroyed = false;
    uint64_t next_token = 1;
    // Each token keeps the module-table reservation that pinned its control, so
    // the control cannot be unregistered while the token is live.
    std::unordered_map<abix_lease, ModuleTable::Reservation> leases;
    std::mutex mutex;
};

namespace {

LeaseRegistry::Registry *state_of(abix_lease_registry *registry) noexcept {
    return reinterpret_cast<LeaseRegistry::Registry *>(registry);
}

}   // namespace

LeaseRegistry::~LeaseRegistry() {
    std::lock_guard<std::mutex> lock(_registry_mutex);
    for (Registry *registry : _registries)
        delete registry;
    _registries.clear();
}

abix_lease_api LeaseRegistry::make_api() noexcept {
    abix_lease_api api{};
    api.abi_version = ABIX_LEASE_API_VERSION;
    api.struct_size = sizeof(abix_lease_api);
    api.host_context = this;
    api.registry_create = &LeaseRegistry::registry_create_entry;
    api.registry_destroy = &LeaseRegistry::registry_destroy_entry;
    api.acquire = &LeaseRegistry::acquire_entry;
    api.release = &LeaseRegistry::release_entry;
    return api;
}

abix_status LeaseRegistry::register_module(ModuleControl &control) {
    return to_lease_status(_modules.register_module(control));
}

abix_status LeaseRegistry::unregister_module(abix_module_instance module) {
    // The module table begins the unload, applies the idle rule and only erases
    // the entry when no lease, pin/unpin hook, in-flight acquire or snapshot
    // still references the control.
    return to_lease_status(_modules.unregister_module(module));
}

std::shared_ptr<ModuleControl> LeaseRegistry::find_module(abix_module_instance module) noexcept {
    auto reservation = _modules.reserve(module);
    if (!reservation) return {};
    auto *snapshot = new (std::nothrow) ModuleSnapshot(std::move(reservation));
    if (snapshot == nullptr) return {};
    // Aliasing constructor: share ownership of the snapshot (and its
    // reservation) while pointing at the control the reservation keeps alive.
    const std::shared_ptr<ModuleSnapshot> holder(snapshot);
    return std::shared_ptr<ModuleControl>(holder, snapshot->reservation.control());
}

abix_status LeaseRegistry::create_registry(abix_lease_registry **out_registry) {
    if (out_registry == nullptr) return ABIX_ERROR_INVALID;
    *out_registry = nullptr;
    auto *registry = new (std::nothrow) Registry();
    if (registry == nullptr) return ABIX_ERROR_INVALID;
    {
        std::lock_guard<std::mutex> lock(_registry_mutex);
        _registries.push_back(registry);
    }
    *out_registry = reinterpret_cast<abix_lease_registry *>(registry);
    return ABIX_SUCCESS;
}

abix_status LeaseRegistry::destroy_registry(abix_lease_registry *registry) {
    if (registry == nullptr) return ABIX_ERROR_INVALID;
    Registry &state = *state_of(registry);
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.destroyed) return ABIX_ERROR_INVALID;
    state.closing = true;
    if (!state.leases.empty()) return ABIX_ERROR_BUSY;
    state.destroyed = true;
    return ABIX_SUCCESS;
}

abix_status LeaseRegistry::acquire(abix_lease_registry *registry, abix_module_instance module, abix_lease *out_lease) {
    if (registry == nullptr || out_lease == nullptr) return ABIX_ERROR_INVALID;
    *out_lease = ABIX_LEASE_INVALID;

    Registry &state = *state_of(registry);
    {
        std::lock_guard<std::mutex> registry_lock(state.mutex);
        if (state.destroyed || state.closing) return ABIX_ERROR_UNLOADING;
    }

    // Phase 1: take a reservation. No Host lock survives this block, so a pin
    // hook may call back into the Host; ABIX fails a re-entrant acquire closed
    // because `pin_status` is already `pinning`.
    auto reservation = _modules.reserve(module);
    if (!reservation) return ABIX_ERROR_NOT_FOUND;
    ModuleControl &control = *reservation.control();
    if (!try_acquire_lease(control)) return ABIX_ERROR_UNLOADING;

    // Phase 2: commit the token. The registry may have entered CLOSING while the
    // pin ran; give the lease back outside every Host lock in that case.
    abix_status status = ABIX_SUCCESS;
    {
        std::lock_guard<std::mutex> registry_lock(state.mutex);
        if (state.destroyed || state.closing) {
            status = ABIX_ERROR_UNLOADING;
        } else if (state.next_token == 0) {
            status = ABIX_ERROR_INVALID;
        } else {
            const abix_lease token = state.next_token;
            state.next_token = token == UINT64_MAX ? 0 : token + 1;
            state.leases.emplace(token, std::move(reservation));
            *out_lease = token;
        }
    }

    if (status != ABIX_SUCCESS) release_lease(control);
    return status;
}

void LeaseRegistry::release(abix_lease_registry *registry, abix_lease lease) noexcept {
    if (registry == nullptr || lease == ABIX_LEASE_INVALID) return;
    Registry &state = *state_of(registry);

    // Detach the token under the registry lock, then drop the module lease
    // without it. The unpin hook (dlclose and module destructors) may re-enter
    // acquire/release/find_module; those paths must not wait on this thread. The
    // reservation kept here holds the control until the hook returns.
    ModuleControl *control = nullptr;
    ModuleTable::Reservation reservation;
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        auto it = state.leases.find(lease);
        if (it == state.leases.end()) return;
        control = it->second.control();
        reservation = std::move(it->second);
        state.leases.erase(it);
    }
    release_lease(*control);
}

abix_status LeaseRegistry::registry_create_entry(void *context, abix_lease_registry **out_registry) {
    if (context == nullptr) return ABIX_ERROR_INVALID;
    return static_cast<LeaseRegistry *>(context)->create_registry(out_registry);
}

abix_status LeaseRegistry::registry_destroy_entry(void *context, abix_lease_registry *registry) {
    if (context == nullptr) return ABIX_ERROR_INVALID;
    return static_cast<LeaseRegistry *>(context)->destroy_registry(registry);
}

abix_status LeaseRegistry::acquire_entry(
    void *context, abix_lease_registry *registry, abix_module_instance module, abix_lease *out_lease) {
    if (context == nullptr) return ABIX_ERROR_INVALID;
    return static_cast<LeaseRegistry *>(context)->acquire(registry, module, out_lease);
}

void LeaseRegistry::release_entry(void *context, abix_lease_registry *registry, abix_lease lease) noexcept {
    if (context == nullptr) return;
    static_cast<LeaseRegistry *>(context)->release(registry, lease);
}

}   // namespace skl::amc::support

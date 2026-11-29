// Host implementation of the ABIX cross-language lease C ABI.
//
// ABIX defines `abix_lease_api`, `abix_lease_registry` and the status values in
// `SKL/ABIX/Interface/OwnerLeaseABI.h`. The Host owns the registry and the module
// table; this class is AMC's public reference Host. It is infrastructure, not
// part of the compiler frontend/backend dependency graph.
//
// Rules implemented here:
//   * the registry is registry-scoped: the same numeric token in two registries
//     is unrelated;
//   * acquire reuses the existing `ModuleControl` lease count;
//   * the Host never calls `try_acquire_lease`/`release_lease` while holding a
//     Host lock. The module table, its lookup/in-flight gate and the idle rule
//     live in ABIX (`SKL/ABIX/Interface/ModuleTable.h`), so a pin/unpin hook may
//     re-enter the Host and ABIX fails a re-entrant acquire closed instead of
//     the Host deadlocking;
//   * `find_module` returns a snapshot that keeps the registration alive;
//     `unregister_module` reports BUSY until every snapshot, in-flight acquire
//     and module lease is gone, so the caller may destroy the `ModuleControl`
//     as soon as `unregister_module` succeeds;
//   * `registry_destroy` enters CLOSING, returns BUSY while leases are live,
//     and rejects new acquires after CLOSING;
//   * release of an unknown or already-released token is a no-op.
#ifndef AMC_SUPPORT_LEASE_REGISTRY_H
#define AMC_SUPPORT_LEASE_REGISTRY_H

#include "SKL/ABIX/Interface/Lease.h"
#include "SKL/ABIX/Interface/ModuleTable.h"
#include "SKL/ABIX/Interface/OwnerLeaseABI.h"
#include "SKL/AMC/Export.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace skl::amc::support {

class SKL_AMC_API LeaseRegistry {
public:
    LeaseRegistry() = default;
    ~LeaseRegistry();

    LeaseRegistry(const LeaseRegistry &) = delete;
    LeaseRegistry &operator=(const LeaseRegistry &) = delete;

    // Fill a C ABI function table that points back at this Host. The Host must
    // outlive every registry and every lease created through the table.
    [[nodiscard]] abix_lease_api make_api() noexcept;

    // Host-side module table. `register_module` assigns a fresh
    // `ModuleInstanceId` and activates the control; `unregister_module` begins
    // draining and returns BUSY while any lease is still live.
    abix_status register_module(skl::abix::poly::ModuleControl &control);
    abix_status unregister_module(abix_module_instance module);

    // Synchronous lookup used by the Host and by tests. Returns null when the
    // module is not registered. A non-null snapshot keeps the registration
    // alive: `unregister_module` reports BUSY until every snapshot is dropped,
    // so `*snapshot` is safe for as long as the snapshot is held.
    [[nodiscard]] std::shared_ptr<skl::abix::poly::ModuleControl> find_module(abix_module_instance module) noexcept;

    // C ABI entry points. These are public so a Host can expose them directly
    // without going through `make_api`.
    abix_status create_registry(abix_lease_registry **out_registry);
    abix_status destroy_registry(abix_lease_registry *registry);
    abix_status acquire(abix_lease_registry *registry, abix_module_instance module, abix_lease *out_lease);
    void release(abix_lease_registry *registry, abix_lease lease) noexcept;

    // Opaque per-registry state. Public only so the .cpp can cast the C handle;
    // it is not part of the Host's usable surface.
    struct Registry;

private:
    static abix_status registry_create_entry(void *context, abix_lease_registry **out_registry);
    static abix_status registry_destroy_entry(void *context, abix_lease_registry *registry);
    static abix_status acquire_entry(
        void *context, abix_lease_registry *registry, abix_module_instance module, abix_lease *out_lease);
    static void release_entry(void *context, abix_lease_registry *registry, abix_lease lease) noexcept;

    // Host-side locking, lookup/in-flight gating and the idle rule are ABIX's
    // (`ModuleTable`); this class owns only the registry-scoped token tables.
    skl::abix::poly::ModuleTable _modules;

    std::mutex _registry_mutex;
    std::vector<Registry *> _registries;
};

}   // namespace skl::amc::support

#endif   // AMC_SUPPORT_LEASE_REGISTRY_H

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
// C++ consumer that drives the exposed type through the ABIX registry bus.
//
// It loads the producing module, discovers the interface through the fixed
// `abix_module_query_v1` entry, resolves the method bindings once, and calls
// them through the cached pointers. An object handle holds a module lease, so
// the module cannot be retired while the object is alive.
#include "SKL/ABIX/DLL/Object.h"
#include "SKL/ABIX/Interface/Interface.h"

using namespace skl::abix;
using namespace skl::abix::poly;

using CreateFn = void *(*)(int);
using GetFn = int (*)(const void *);
using AddFn = void (*)(void *, int);
using DestroyFn = void (*)(void *);

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: cpp_consumer <module>\n");
        return 2;
    }
    dll::Object library;
    dll::LoadOptions load_options;
    load_options.mode = dll::LoadMode::automatic;
    if (!library.load(argv[1], load_options)) {
        fprintf(stderr, "load failed\n");
        return 1;
    }

    ModuleCatalog<> registry;
    ModuleControl control;
    control.name = "counter";
    if (!discover_module(library, control, registry).ok()) {
        fprintf(stderr, "discover failed\n");
        return 1;
    }
    if (registry.interface_count() != 1) {
        fprintf(stderr, "expected one interface\n");
        return 1;
    }
    const ModuleInterface *binding = registry.interface_at(0);

    auto create = reinterpret_cast<CreateFn>(library.find_symbol("abix_Counter_create"));
    auto destroy = reinterpret_cast<DestroyFn>(library.find_symbol("abix_Counter_destroy"));
    if (create == nullptr || destroy == nullptr) {
        fprintf(stderr, "create/destroy missing\n");
        return 1;
    }
    void *object = create(40);
    if (object == nullptr) {
        fprintf(stderr, "create returned null\n");
        return 1;
    }

    {
        // Raw discovery binding: the exposed class has no declared Traits
        // contract, so this path intentionally does not compare signatures.
        // The lease still keeps the module loaded for the call scope.
        auto bound = bind_interface_raw(*binding, object);
        if (!bound.valid()) {
            fprintf(stderr, "bind failed\n");
            return 1;
        }
        const auto get = bound.ref.method<GetFn>(0);
        const auto add = bound.ref.method<AddFn>(1);
        if (get == nullptr || add == nullptr) {
            fprintf(stderr, "method missing\n");
            return 1;
        }
        if (get(bound.ref.object()) != 40) {
            fprintf(stderr, "get before add\n");
            return 1;
        }
        add(bound.ref.object(), 2);
        if (get(bound.ref.object()) != 42) {
            fprintf(stderr, "get after add\n");
            return 1;
        }
        // A held lease defers retiring the module.
        if (registry.unregister_module(control.id) != ModuleStatus::busy) {
            fprintf(stderr, "module was not held\n");
            return 1;
        }
    }

    // Owner ABI: release through the creator's destroy entry.
    destroy(object);
    if (registry.unregister_module(control.id) != ModuleStatus::ok) {
        fprintf(stderr, "unregister failed\n");
        return 1;
    }
    if (!library.unload()) {
        fprintf(stderr, "unload failed\n");
        return 1;
    }

    // Lifecycle contract: a live lease defers unload, and the module only
    // becomes idle after the lease is released.
    ModuleControl lifecycle;
    lifecycle.name = "lifecycle";
    if (!activate_module(lifecycle)) {
        fprintf(stderr, "activate failed\n");
        return 1;
    }
    auto lease = acquire_lease(lifecycle);
    if (!lease.valid()) {
        fprintf(stderr, "lease failed\n");
        return 1;
    }
    if (!begin_unload(lifecycle)) {
        fprintf(stderr, "begin_unload failed\n");
        return 1;
    }
    if (wait_for_idle(lifecycle)) {
        fprintf(stderr, "idle with live lease\n");
        return 1;
    }
    lease.release();
    if (!wait_for_idle(lifecycle)) {
        fprintf(stderr, "never idle\n");
        return 1;
    }
    mark_unloaded(lifecycle);

    printf("expose registry: OK\n");
    return 0;
}

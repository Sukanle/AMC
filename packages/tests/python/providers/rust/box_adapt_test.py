#!/usr/bin/env python3
"""Explicit `Box<T>` owned-handle test.

Usage:
    box_adapt_test.py <amc_bin_dir> [source_root]

Builds a Rust fixture whose ordinary functions take and return `Box<BoxWidget>`.
`[[rust.bring]]` + `[[adapt]]` turn the boxed value into an owned pointer, and
the explicit `[[owned]]` / `[[contract]]` declarations name the create/destroy
pair. The test compiles the provider, generates the Rust projection and runs a
consumer that exercises the RAII wrapper and ownership transfer.
"""

import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from buildenv import module_flags, workspace_flags, workspace_ldflags


def compiler_runtime_dirs(cxx, workspace):
    """Library directories for the libstdc++ the workspace compiled and linked with."""
    dirs = []

    def add(directory):
        normalized = os.path.normpath(str(directory))
        if normalized not in dirs:
            dirs.append(normalized)

    for argument in workspace:
        if argument.startswith(("-I", "-isystem")):
            include_dir = argument[8:] if argument.startswith("-isystem") else argument[2:]
            if include_dir.endswith("/cxx"):
                library_dir = Path(include_dir).parent / "lib"
                if library_dir.is_dir():
                    add(library_dir)
    if sys.platform not in ("win32", "darwin"):
        for library in ("libstdc++.so.6", "libgcc_s.so.1"):
            result = subprocess.run([cxx, "-print-file-name=" + library], capture_output=True, text=True)
            path = result.stdout.strip()
            if os.path.isabs(path) and os.path.isfile(path):
                add(os.path.dirname(path))
    return dirs


def compiler_runtime_rpath(cxx, workspace):
    """rpath flags for the libstdc++ the workspace compiled and linked with."""
    return ["-Wl,-rpath," + directory for directory in compiler_runtime_dirs(cxx, workspace)]


def zig_target_flags():
    if sys.platform.startswith("linux"):
        arch = "aarch64" if platform.machine().lower() in ("aarch64", "arm64") else "x86_64"
        return ["-target", arch + "-linux-gnu"]
    return []


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def module_path(work, name):
    if sys.platform == "darwin":
        return os.path.join(work, "lib" + name + ".dylib")
    if sys.platform == "win32":
        return os.path.join(work, name + ".dll")
    return os.path.join(work, "lib" + name + ".so")


def find_runtime_library(build_dir: Path):
    """Return the artifact-layer runtime for this build configuration.

    The default build ships static `libabix-format.a`; with
    `-DAMC_ARTIFACT_SHARED=ON` the same target is a versioned shared library.
    """
    for name in (
        "libabix-format.a",
        "libabix-format.lib",
        "libabix-format.so",
        "libabix-format.dylib",
        "abix-format.dll",
    ):
        candidate = build_dir / name
        if candidate.is_file():
            return candidate
    for pattern in ("libabix-format.so.*", "libabix-format.*.dylib"):
        matches = sorted(build_dir.glob(pattern))
        if matches:
            return matches[0]
    return None


def runtime_search_flags(library) -> list:
    """rpath flags needed when the runtime is a shared object."""
    if not library:
        return []
    name = Path(library).name
    if name.endswith((".so", ".dylib")) or ".so." in name:
        return ["-Wl,-rpath," + str(Path(library).parent)]
    return []


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: box_adapt_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(argv[0]).resolve()
    source_root = Path(argv[1]).resolve() if len(argv) > 1 else bin_dir.parent.parent
    fixtures = source_root / "packages" / "tests" / "python" / "fixtures"
    if not fixtures.is_dir():
        fixtures = source_root / "AMC" / "packages" / "tests" / "python" / "fixtures"
    amc = bin_dir / exe("amc")
    runtime_archive = find_runtime_library(bin_dir.parent)
    runtime_archive = str(runtime_archive) if runtime_archive else None
    # ABIX runtime state is split into three shared libraries. Manual test links
    # that pull in libabix-format must also carry them.
    runtime_link = []
    runtime_lib_dir = bin_dir.parent / "lib"
    runtime_names = ("abix-runtime-rcu", "abix-runtime-pool", "abix-runtime-search")
    for suffix in (".so", ".dylib", ".dll.a", ".a", ".lib"):
        if all(
            (runtime_lib_dir / ("lib" + name + suffix if not suffix == ".lib" else name + suffix)).is_file()
            for name in runtime_names
        ):
            runtime_link = ["-L" + str(runtime_lib_dir)] + ["-l" + name for name in runtime_names]
            if suffix in (".so", ".dylib"):
                runtime_link.append("-Wl,-rpath," + str(runtime_lib_dir))
            break
    runtime_link += runtime_search_flags(runtime_archive)

    def runtime_env(*directories):
        """Environment that makes the module and ABIX runtime DLLs loadable."""
        env = dict(os.environ)
        dirs = [str(directory) for directory in (*directories, runtime_lib_dir, bin_dir)]
        if sys.platform == "win32":
            env["PATH"] = os.pathsep.join(dirs + [env.get("PATH", "")])
        else:
            env["LD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("LD_LIBRARY_PATH", "")])
            env["DYLD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("DYLD_LIBRARY_PATH", "")])
        return env

    rustc = shutil.which("rustc")
    zig = shutil.which("zig")
    if not rustc:
        print("  [SKIP] rustc is required for the Box adaptation test")
        return 0

    work = tempfile.mkdtemp(prefix="amc-rust-box.")
    passed = failed = 0

    def check(ok, message, detail=""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print("  [PASS] " + message)
        else:
            failed += 1
            print("  [FAIL] " + message + ((" :: " + detail) if detail else ""))
        return ok

    def run(args, **kwargs):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", **kwargs)

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    try:
        for name in ("rust_box_api.rs", "rust_box_api.abic.toml"):
            shutil.copyfile(os.path.join(fixtures, "rust", "containers", name), os.path.join(work, name))
        config = os.path.join(work, "rust_box_api.abic.toml")
        out = os.path.join(work, "out")
        artifact = os.path.join(out, "rust_box_api.abix")

        result = run([str(amc), "build", "-c", config, "-B", out])
        if not check(
            result.returncode == 0 and os.path.isfile(artifact),
            "explicit Box owned handle built",
            output(result)[-600:],
        ):
            return 1

        thunks = open(os.path.join(work, "box_thunks.rs"), encoding="utf-8").read()
        check("Box::into_raw(crate::box_widget_make" in thunks, "Box return becomes an owned raw handle")
        check("Box::from_raw(p0)" in thunks, "Box parameter takes ownership")
        check("-> *mut BoxWidget" in thunks, "wrapper return type is the owned pointer")

        for function, expected_kind in (("box_widget_make", "pointer"), ("box_widget_value", "primitive")):
            result = run([str(amc), "query", artifact, "--function", function, "--format", "json"])
            if check(result.returncode == 0, f"{function} is recorded", output(result)[-300:]):
                match = json.loads(result.stdout).get("matches", [{}])[0]
                if function == "box_widget_make":
                    check(
                        match.get("return_type_name", "").startswith("*mut")
                        and "BoxWidget" in match.get("return_type_name", ""),
                        "create returns the owned pointer type",
                    )
                else:
                    parameter = (match.get("parameters") or [{}])[0]
                    check(
                        parameter.get("type_name", "").startswith("*mut")
                        and "BoxWidget" in parameter.get("type_name", ""),
                        "consume takes the owned pointer type",
                    )

        gen = os.path.join(work, "gen")
        result = run([str(amc), "generate", artifact, "-l", "rust", "-o", gen])
        if not check(result.returncode == 0, "Rust projection generated", output(result)[-400:]):
            return 1
        projection = open(os.path.join(gen, "amc_generated.rs"), encoding="utf-8").read()
        check("pub struct OwnedBoxWidget" in projection, "owned Box type becomes an RAII wrapper")
        check("box_widget_destroy(self.ptr)" in projection, "RAII wrapper calls the declared destroy")

        provider_root = os.path.join(work, "provider.rs")
        with open(provider_root, "w", encoding="utf-8") as handle:
            handle.write('include!("rust_box_api.rs");\n')
            handle.write('include!("box_thunks.rs");\n')
        provider = module_path(work, "rust_box_api")
        result = run([rustc, "--edition", "2021", "--crate-type", "cdylib", provider_root, "-o", provider])
        if not check(result.returncode == 0, "native Box provider compiled", output(result)[-500:]):
            return 1

        consumer = os.path.join(work, "consumer.rs")
        with open(consumer, "w", encoding="utf-8") as handle:
            handle.write("""#[path = "gen/amc_generated.rs"]
pub mod abix;

mod skl {
    pub use crate::abix;
}
use skl::abix::*;

fn main() {
    unsafe {
        assert_eq!(box_widget_live(), 0);
        let owned = OwnedBoxWidget::create(7).expect("create");
        assert_eq!(owned.as_ref().value, 7);
        assert_eq!(box_widget_live(), 1);
        let ptr = owned.into_raw();
        assert_eq!(box_widget_value(ptr), 7);
        assert_eq!(box_widget_live(), 0, "Box transfer consumed the value");
    }
    println!("rust box: OK");
}
""")
        consumer_bin = os.path.join(work, exe("consumer"))
        link = ["-L", "native=" + work, "-l", "dylib=rust_box_api"]
        if sys.platform != "win32":
            link += ["-C", "link-arg=-Wl,-rpath," + work]
        result = run([rustc, "--edition", "2021", consumer, "-o", consumer_bin] + link)
        if check(result.returncode == 0, "Box consumer compiled", output(result)[-500:]):
            env = runtime_env(work)
            result = run([consumer_bin], env=env)
            check(
                result.returncode == 0 and "rust box: OK" in output(result),
                "consumer drives create, transfer and destroy",
                output(result)[-500:],
            )

        # ABIX v0.4.0 owner handle: Box<T> maps to abix_owner_T with the
        # canonical object/mode/flags/destroy/module_instance layout.
        owner_dir = os.path.join(work, "owner")
        os.makedirs(owner_dir, exist_ok=True)
        shutil.copyfile(os.path.join(work, "rust_box_api.rs"), os.path.join(owner_dir, "rust_box_api.rs"))
        owner_config = os.path.join(owner_dir, "rust_box_owner.abic.toml")
        with open(owner_config, "w", encoding="utf-8") as handle:
            handle.write("""[package]
name = "rust_box_owner"
version = "0.1"

[[expose]]
output = "rust_box_owner.abix"
language = "rust"
files = ["rust_box_api.rs"]
symbols = ["BoxWidget", "box_widget_live"]

[[adapt]]
native = "Box"
target = "abix_owner_BoxWidget"

[[rust.bring]]
function = "box_widget_make"
as = "box_widget_make"

[[rust.bring]]
function = "box_widget_value"
as = "box_widget_value"


[thunks]
output = "box_owner_thunks.rs"

""")
        result = run([str(amc), "build", "-c", owner_config, "-B", os.path.join(owner_dir, "out")])
        owner_artifact = os.path.join(owner_dir, "out", "rust_box_owner.abix")
        if check(
            result.returncode == 0 and os.path.isfile(owner_artifact), "owner handle Box build", output(result)[-600:]
        ):
            owner_thunks = open(os.path.join(owner_dir, "box_owner_thunks.rs"), encoding="utf-8").read()
            check(
                "pub struct abix_owner_BoxWidget" in owner_thunks
                and "mode: 1" in owner_thunks
                and "Box::into_raw(__amc_value)" in owner_thunks,
                "owner handle return is generated",
            )
            check("Box::from_raw(p0.object as *mut BoxWidget)" in owner_thunks, "owner handle parameter is unwrapped")
            check("__amc_owner_destroy_BoxWidget" in owner_thunks, "owner handle destroy trampoline is generated")
            check(
                "amc_module_set_instance" in owner_thunks and "__AMC_MODULE_INSTANCE.load" in owner_thunks,
                "owner handle carries the provider module instance",
            )
            for function, expected in (
                ("box_widget_make", "abix_owner_BoxWidget"),
                ("box_widget_value", "abix_owner_BoxWidget"),
            ):
                result = run([str(amc), "query", owner_artifact, "--function", function, "--format", "json"])
                if check(result.returncode == 0, f"owner {function} is recorded", output(result)[-300:]):
                    match = json.loads(result.stdout).get("matches", [{}])[0]
                    if function == "box_widget_make":
                        check(match.get("return_type_name") == expected, "owner make returns the owner handle")
                    else:
                        parameter = (match.get("parameters") or [{}])[0]
                        check(parameter.get("type_name") == expected, "owner consume takes the owner handle")
            owner_gen = os.path.join(owner_dir, "gen")
            result = run([str(amc), "generate", owner_artifact, "-l", "rust", "-o", owner_gen])
            if check(result.returncode == 0, "owner Box Rust projection generated", output(result)[-400:]):
                owner_projection = open(os.path.join(owner_gen, "amc_generated.rs"), encoding="utf-8").read()
                check(
                    "pub struct OwnerOfBoxWidget" in owner_projection
                    and "pub struct BorrowedOwnerOfBoxWidget" in owner_projection
                    and "impl LeaseOwned for OwnerOfBoxWidget" in owner_projection
                    and "impl Drop for OwnerOfBoxWidget" not in owner_projection
                    and "pub fn from_handle" in owner_projection
                    and "pub fn into_handle" in owner_projection,
                    "owner/borrowed/leased typestate wrappers are generated",
                )
                check(
                    "pub mod safe" in owner_projection and "pub fn box_widget_make" in owner_projection,
                    "safe owner facade is generated",
                )
                check(
                    "pub struct LeaseHost" in owner_projection
                    and "pub enum LeaseError" in owner_projection
                    and "pub use super::{LeaseError, LeaseGuard, LeaseHost}" in owner_projection,
                    "safe lease host facade is generated",
                )

            owner_root = os.path.join(owner_dir, "provider.rs")
            with open(owner_root, "w", encoding="utf-8") as handle:
                handle.write('include!("rust_box_api.rs");\n')
                handle.write('include!("box_owner_thunks.rs");\n')
            owner_provider = module_path(owner_dir, "rust_box_owner")
            result = run([rustc, "--edition", "2021", "--crate-type", "cdylib", owner_root, "-o", owner_provider])
            if check(result.returncode == 0, "owner Box provider compiled", output(result)[-500:]):
                owner_consumer = os.path.join(owner_dir, "consumer.py")
                with open(owner_consumer, "w", encoding="utf-8") as handle:
                    handle.write("""import ctypes, os, sys
class Owner(ctypes.Structure):
    _fields_ = [("object", ctypes.c_void_p), ("mode", ctypes.c_uint32), ("flags", ctypes.c_uint32),
                ("destroy", ctypes.c_void_p), ("module_instance", ctypes.c_uint64)]
base = 'rust_box_owner'
if sys.platform == 'win32':
    module = base + '.dll'
elif sys.platform == 'darwin':
    module = 'lib' + base + '.dylib'
else:
    module = 'lib' + base + '.so'
lib = ctypes.CDLL(os.path.join(os.path.dirname(os.path.abspath(__file__)), module))
lib.amc_module_set_instance.argtypes = [ctypes.c_uint64]
lib.amc_module_set_instance(0x5A5A)
lib.box_widget_make.argtypes = [ctypes.c_int32]
lib.box_widget_make.restype = Owner
lib.box_widget_value.argtypes = [Owner]
lib.box_widget_value.restype = ctypes.c_int32
lib.box_widget_live.restype = ctypes.c_size_t
handle = lib.box_widget_make(7)
assert handle.object and handle.mode == 1 and handle.destroy
assert handle.module_instance == 0x5A5A
assert lib.box_widget_live() == 1
assert lib.box_widget_value(handle) == 7
assert lib.box_widget_live() == 0
handle2 = lib.box_widget_make(9)
ctypes.CFUNCTYPE(None, ctypes.c_void_p)(handle2.destroy)(handle2.object)
assert lib.box_widget_live() == 0
print('owner box: OK')
""")
                env = runtime_env(owner_dir)
                result = run([sys.executable, owner_consumer], env=env)
                check(
                    result.returncode == 0 and "owner box: OK" in output(result),
                    "owner handle create/consume/destroy runs",
                    output(result)[-500:],
                )

            if zig:
                owner_zig_gen = os.path.join(owner_dir, "gen_zig")
                result = run([str(amc), "generate", owner_artifact, "-l", "zig", "-o", owner_zig_gen])
                if check(result.returncode == 0, "owner Box Zig projection generated", output(result)[-400:]):
                    owner_zig = open(os.path.join(owner_zig_gen, "amc_generated.zig"), encoding="utf-8").read()
                    check(
                        "pub const OwnerOfBoxWidget" in owner_zig
                        and "pub fn from_raw(raw: abix_owner_BoxWidget)" in owner_zig
                        and "amc_owner_owned" in owner_zig,
                        "Zig owner handle RAII wrapper is generated with an envelope check",
                    )
                    check(
                        "pub fn deinit(self: *OwnerOfBoxWidget)" in owner_zig
                        and "pub fn into_raw(self: *OwnerOfBoxWidget) abix_owner_BoxWidget" in owner_zig,
                        "Zig owner handle exposes deinit and ownership transfer",
                    )
                    zig_owner = os.path.join(owner_dir, "owner_consumer.zig")
                    with open(zig_owner, "w", encoding="utf-8") as handle:
                        handle.write("""const std = @import("std");
const abi = @import("gen_zig/amc_generated.zig");

extern fn amc_module_set_instance(instance: u64) void;
extern fn box_widget_live() usize;

pub fn main() !void {
    amc_module_set_instance(0x5A5A);

    var owned = abi.OwnerOfBoxWidget.from_raw(abi.box_widget_make(7)) orelse
        return error.BadOwner;
    if (owned.object() == null) return error.NullObject;
    if (owned.module_instance() != 0x5A5A) return error.BadModuleInstance;
    if (box_widget_live() != 1) return error.LiveAfterCreate;

    // Transfer: the callee takes ownership and destroys the object.
    if (abi.box_widget_value(owned.into_raw()) != 7) return error.BadValue;
    if (box_widget_live() != 0) return error.LiveAfterTransfer;
    owned.deinit(); // no-op after transfer

    var second = abi.OwnerOfBoxWidget.from_raw(abi.box_widget_make(9)) orelse
        return error.BadSecond;
    second.deinit();
    second.deinit(); // repeated deinit is a documented no-op
    if (box_widget_live() != 0) return error.LiveAfterDeinit;

    // Negative: a borrowed envelope must not be adopted.
    const borrowed = abi.abix_owner_BoxWidget{
        .object = null, .mode = 0, .flags = 0, .destroy = null, .module_instance = 0,
    };
    if (abi.OwnerOfBoxWidget.from_raw(borrowed) != null) return error.BorrowedAccepted;

    std.debug.print("zig owner box: OK\\n", .{});
}
""")
                    if sys.platform != "win32":
                        zig_owner_bin = os.path.join(owner_dir, exe("owner_consumer_zig"))
                        result = run(
                            [
                                zig,
                                "build-exe",
                                zig_owner,
                                *zig_target_flags(),
                                "-lc",
                                "-L",
                                owner_dir,
                                "-lrust_box_owner",
                                "-femit-bin=" + zig_owner_bin,
                            ]
                        )
                        if check(result.returncode == 0, "Zig owner handle consumer compiled", output(result)[-600:]):
                            result = run([zig_owner_bin], env=runtime_env(owner_dir))
                            check(
                                result.returncode == 0 and "zig owner box: OK" in output(result),
                                "Zig owner handle RAII releases through destroy",
                                output(result)[-600:],
                            )

            safe_consumer = os.path.join(owner_dir, "safe_consumer.rs")
            with open(safe_consumer, "w", encoding="utf-8") as handle:
                handle.write("""#![deny(unsafe_code)]
#[path = "gen/amc_generated.rs"]
pub mod abix;

mod skl {
    pub use crate::abix;
}
use skl::abix::safe::*;
use skl::abix::OwnerOfBoxWidget;

// Test double for the Host function table. Only this setup module needs
// `unsafe`; the code that consumes the generated safe API does not.
#[allow(unsafe_code)]
mod test_api {
    use core::ffi::c_void;
    use core::sync::atomic::{AtomicU32, Ordering};
    use crate::abix::{abix_lease_api, ABIX_ERROR_UNLOADING, ABIX_LEASE_API_VERSION, ABIX_SUCCESS};

    static ACQUIRED: AtomicU32 = AtomicU32::new(0);
    static RELEASED: AtomicU32 = AtomicU32::new(0);

    unsafe extern "C" fn acquire(
        _host: *mut c_void,
        _registry: *mut c_void,
        module: u64,
        lease: *mut u64,
    ) -> i32 {
        if module == 999 {
            return ABIX_ERROR_UNLOADING;
        }
        ACQUIRED.fetch_add(1, Ordering::Relaxed);
        unsafe { *lease = 1; }
        ABIX_SUCCESS
    }

    unsafe extern "C" fn release(_host: *mut c_void, _registry: *mut c_void, _lease: u64) {
        RELEASED.fetch_add(1, Ordering::Relaxed);
    }

    pub fn api() -> &'static abix_lease_api {
        Box::leak(Box::new(abix_lease_api {
            abi_version: ABIX_LEASE_API_VERSION,
            struct_size: core::mem::size_of::<abix_lease_api>() as u32,
            host_context: core::ptr::null_mut(),
            registry_create: None,
            registry_destroy: None,
            acquire: Some(acquire),
            release: Some(release),
        }))
    }

    pub fn bad_api() -> &'static abix_lease_api {
        let mut api = *api();
        api.abi_version = ABIX_LEASE_API_VERSION + 1;
        Box::leak(Box::new(api))
    }

    pub fn registry() -> core::ptr::NonNull<c_void> {
        let value: core::ptr::NonNull<u64> = core::ptr::NonNull::from(Box::leak(Box::new(0u64)));
        value.cast()
    }

    pub fn counts() -> (u32, u32) {
        (ACQUIRED.load(Ordering::Relaxed), RELEASED.load(Ordering::Relaxed))
    }
}

// Revalidating a transferred handle is the explicit escape hatch; destroying it
// without a LeaseGuard is unsafe because the module lease is not proven.
#[allow(unsafe_code)]
fn destroy_revalidated(raw: skl::abix::abix_owner_BoxWidget) {
    let mut owner = OwnerOfBoxWidget::from_handle(raw).expect("revalidated handle");
    // Safety: the provider module for this fixture is linked statically and
    // therefore outlives the handle.
    unsafe { owner.destroy(); }
}

fn main() {
    let owner = box_widget_make(7).expect("owner");
    assert_eq!(box_widget_live(), 1);
    assert_eq!(box_widget_value(owner), 7);
    assert_eq!(box_widget_live(), 0);

    // into_handle transfers the raw handle without a second drop.
    let owner = box_widget_make(1).expect("owner");
    let raw = owner.into_handle();
    destroy_revalidated(raw);
    assert_eq!(box_widget_live(), 0);

    // Invalid handles fail closed instead of adopting foreign memory.
    let object = core::ptr::NonNull::<core::ffi::c_void>::dangling().as_ptr();
    let destroy = core::ptr::NonNull::<core::ffi::c_void>::dangling().as_ptr();
    assert!(OwnerOfBoxWidget::from_handle(skl::abix::abix_owner_BoxWidget {
        object: core::ptr::null_mut(), mode: 1, flags: 0, destroy, module_instance: 0,
    }).is_none());
    assert!(OwnerOfBoxWidget::from_handle(skl::abix::abix_owner_BoxWidget {
        object, mode: 0, flags: 0, destroy, module_instance: 0,
    }).is_none());
    assert!(OwnerOfBoxWidget::from_handle(skl::abix::abix_owner_BoxWidget {
        object, mode: 1, flags: 0, destroy: core::ptr::null_mut(), module_instance: 0,
    }).is_none());

    let host = LeaseHost::new(test_api::api(), test_api::registry()).expect("lease host");
    assert!(matches!(LeaseHost::new(test_api::bad_api(), test_api::registry()),
                     Err(LeaseError::InvalidApi)));
    {
        let guard = host.guard(0x1234, || box_widget_make(9).ok()).expect("lease guard");
        assert!(!guard.owner().object().is_null());
        assert_eq!(box_widget_live(), 1);
    }
    assert_eq!(box_widget_live(), 0);

    let failed_acquire = host.guard(999, || None::<OwnerOfBoxWidget>);
    assert!(matches!(failed_acquire, Err(LeaseError::AcquireFailed(_))));
    let failed_create = host.guard(1, || None::<OwnerOfBoxWidget>);
    assert!(matches!(failed_create, Err(LeaseError::CreateFailed)));
    assert_eq!(test_api::counts(), (2, 2));

    println!("safe owner: OK");
}
""")
            safe_bin = os.path.join(owner_dir, exe("safe_consumer"))
            link = ["-L", "native=" + owner_dir, "-l", "dylib=rust_box_owner"]
            if sys.platform != "win32":
                link += ["-C", "link-arg=-Wl,-rpath," + owner_dir]
            result = run([rustc, "--edition", "2021", safe_consumer, "-o", safe_bin] + link)
            if check(result.returncode == 0, "safe owner consumer compiled", output(result)[-600:]):
                env = runtime_env(owner_dir)
                result = run([safe_bin], env=env)
                check(
                    result.returncode == 0 and "safe owner: OK" in output(result),
                    "safe owner facade runs without unsafe",
                    output(result)[-600:],
                )

            cpp_header = os.path.join(owner_dir, "owner_gen.hpp")
            result = run([str(amc), "generate", owner_artifact, "-l", "cpp", "-o", cpp_header])
            if check(result.returncode == 0, "owner handle C++ projection generated", output(result)[-400:]):
                header = open(cpp_header, encoding="utf-8").read()
                check("class OwnerOfBoxWidget" in header, "C++ owner handle RAII wrapper is generated")
                check(
                    "class LeaseGuard" in header and "#include <SKL/ABIX/CABI/OwnerLease.h>" in header,
                    "C++ lease guard is generated",
                )
                cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
                module = module_flags()
                workspace = workspace_flags()
                if cxx and module and workspace:
                    include_flags = ["-std=c++23", *module, *workspace, "-I" + owner_dir]
                    cpp_consumer = os.path.join(owner_dir, "owner_consumer.cpp")
                    with open(cpp_consumer, "w", encoding="utf-8") as handle:
                        handle.write("""import skl.abix.model;
import skl.abix.metadata;
import skl.abix.runtime;
#include "owner_gen.hpp"

extern "C" {
void amc_module_set_instance(uint64_t instance);
::skl::amc::generated::abix_owner_BoxWidget box_widget_make(int32_t value);
int32_t box_widget_value(::skl::amc::generated::abix_owner_BoxWidget widget);
size_t box_widget_live();
}

int main() {
    amc_module_set_instance(0x4321);
    auto owner = ::skl::amc::generated::OwnerOfBoxWidget(box_widget_make(7));
    if (!owner || owner.object() == nullptr) return 1;
    if (owner.module_instance() != 0x4321) return 6;
    if (box_widget_live() != 1) return 2;
    if (box_widget_value(owner.release()) != 7) return 3;
    if (box_widget_live() != 0) return 4;
    {
        auto second = ::skl::amc::generated::OwnerOfBoxWidget(box_widget_make(9));
        second.destroy();
    }
    if (box_widget_live() != 0) return 5;
    return 0;
}
""")
                    result = run([cxx, *include_flags, "-fsyntax-only", cpp_consumer])
                    check(result.returncode == 0, "C++ owner handle projection compiles", output(result)[-500:])
                    if sys.platform != "win32":
                        cpp_consumer_bin = os.path.join(owner_dir, exe("consumer_cpp"))
                        link = [
                            "-L" + owner_dir,
                            "-lrust_box_owner",
                            "-Wl,-rpath," + owner_dir,
                            *workspace_ldflags(),
                            *compiler_runtime_rpath(cxx, workspace),
                        ]
                        result = run([cxx, *include_flags, cpp_consumer, "-o", cpp_consumer_bin] + link)
                        if check(result.returncode == 0, "C++ owner handle consumer linked", output(result)[-500:]):
                            env = runtime_env(owner_dir, *compiler_runtime_dirs(cxx, workspace))
                            result = run([cpp_consumer_bin], env=env)
                            check(
                                result.returncode == 0,
                                "C++ owner handle RAII releases through destroy",
                                output(result)[-500:],
                            )

                    if runtime_archive:
                        cpp_lease = os.path.join(owner_dir, "lease_guard_consumer.cpp")
                        with open(cpp_lease, "w", encoding="utf-8") as handle:
                            handle.write("""#include "owner_gen.hpp"
#include "SKL/AMC/Support/LeaseRegistry.h"

extern "C" {
void amc_module_set_instance(uint64_t instance);
::skl::amc::generated::abix_owner_BoxWidget box_widget_make(int32_t value);
int32_t box_widget_value(::skl::amc::generated::abix_owner_BoxWidget widget);
size_t box_widget_live();
}

int main() {
    using Owner = ::skl::amc::generated::OwnerOfBoxWidget;
    using Guard = ::skl::amc::generated::LeaseGuard<Owner>;

    skl::amc::support::LeaseRegistry host;
    abix_lease_api api = host.make_api();
    abix_lease_registry *registry = nullptr;
    if (host.create_registry(&registry) != ABIX_SUCCESS || registry == nullptr) return 1;

    skl::abix::poly::ModuleControl control;
    control.name = "rust_box_owner";
    if (host.register_module(control) != ABIX_SUCCESS) return 2;
    amc_module_set_instance(control.id);

    {
        auto guard = Guard::acquire(&api, registry, control.id, [&] { return Owner(box_widget_make(7)); });
        if (!guard) return 3;
        if (!guard.owner() || guard.owner().object() == nullptr) return 4;
        if (guard.owner().module_instance() != control.id) return 5;
        if (box_widget_live() != 1) return 6;
        if (host.unregister_module(control.id) != ABIX_ERROR_BUSY) return 7;
        if (host.find_module(control.id) == nullptr) return 8;
    }
    if (box_widget_live() != 0) return 9;
    if (host.find_module(control.id) == nullptr) return 10;
    if (::skl::abix::poly::module_lease_count(*host.find_module(control.id)) != 0) return 11;
    if (host.unregister_module(control.id) != ABIX_SUCCESS) return 12;

    skl::abix::poly::ModuleControl control2;
    control2.name = "rust_box_owner_2";
    if (host.register_module(control2) != ABIX_SUCCESS) return 13;
    amc_module_set_instance(control2.id);
    auto bad = Guard::acquire(&api, registry, control2.id, [] { return Owner{}; });
    if (bad) return 14;
    if (host.find_module(control2.id) == nullptr || ::skl::abix::poly::module_lease_count(*host.find_module(control2.id)) != 0) return 15;
    if (host.unregister_module(control2.id) != ABIX_SUCCESS) return 16;

    abix_lease_api bad_api = api;
    bad_api.abi_version = 2;
    skl::abix::poly::ModuleControl control3;
    control3.name = "rust_box_owner_3";
    if (host.register_module(control3) != ABIX_SUCCESS) return 17;
    auto invalid = Guard::acquire(&bad_api, registry, control3.id, [] { return Owner{}; });
    if (invalid) return 18;
    if (host.find_module(control3.id) == nullptr || ::skl::abix::poly::module_lease_count(*host.find_module(control3.id)) != 0) return 19;
    if (host.unregister_module(control3.id) != ABIX_SUCCESS) return 20;

    if (host.destroy_registry(registry) != ABIX_SUCCESS) return 21;

    // Two registries with the same numeric token must not affect each other.
    skl::amc::support::LeaseRegistry host_a;
    skl::amc::support::LeaseRegistry host_b;
    abix_lease_api api_a = host_a.make_api();
    abix_lease_api api_b = host_b.make_api();
    abix_lease_registry *registry_a = nullptr;
    abix_lease_registry *registry_b = nullptr;
    if (host_a.create_registry(&registry_a) != ABIX_SUCCESS) return 22;
    if (host_b.create_registry(&registry_b) != ABIX_SUCCESS) return 23;

    skl::abix::poly::ModuleControl control_a;
    control_a.name = "rust_box_owner_a";
    skl::abix::poly::ModuleControl control_b;
    control_b.name = "rust_box_owner_b";
    if (host_a.register_module(control_a) != ABIX_SUCCESS) return 24;
    if (host_b.register_module(control_b) != ABIX_SUCCESS) return 25;

    amc_module_set_instance(control_a.id);
    auto guard_a = Guard::acquire(&api_a, registry_a, control_a.id, [&] { return Owner(box_widget_make(11)); });
    if (!guard_a) return 26;
    amc_module_set_instance(control_b.id);
    auto guard_b = Guard::acquire(&api_b, registry_b, control_b.id, [&] { return Owner(box_widget_make(12)); });
    if (!guard_b) return 27;
    if (guard_a.owner().module_instance() != control_a.id) return 28;
    if (guard_b.owner().module_instance() != control_b.id) return 29;
    if (box_widget_live() != 2) return 30;
    if (host_a.find_module(control_a.id) == nullptr || ::skl::abix::poly::module_lease_count(*host_a.find_module(control_a.id)) != 1)
        return 31;
    if (host_b.find_module(control_b.id) == nullptr || ::skl::abix::poly::module_lease_count(*host_b.find_module(control_b.id)) != 1)
        return 32;
    guard_a.reset();
    if (box_widget_live() != 1) return 33;
    if (::skl::abix::poly::module_lease_count(*host_a.find_module(control_a.id)) != 0) return 34;
    if (::skl::abix::poly::module_lease_count(*host_b.find_module(control_b.id)) != 1) return 35;
    guard_b.reset();
    if (box_widget_live() != 0) return 36;
    if (::skl::abix::poly::module_lease_count(*host_b.find_module(control_b.id)) != 0) return 37;
    if (host_a.unregister_module(control_a.id) != ABIX_SUCCESS) return 38;
    if (host_b.unregister_module(control_b.id) != ABIX_SUCCESS) return 39;
    if (host_a.destroy_registry(registry_a) != ABIX_SUCCESS) return 40;
    if (host_b.destroy_registry(registry_b) != ABIX_SUCCESS) return 41;
    return 0;
}
""")
                        cpp_lease_bin = os.path.join(owner_dir, exe("lease_guard_cpp"))
                        link = [
                            "-L" + owner_dir,
                            "-lrust_box_owner",
                            "-Wl,-rpath," + owner_dir,
                            "-pthread",
                            runtime_archive,
                        ] + runtime_link
                        result = run([cxx, "-std=c++17"] + include_flags + [cpp_lease, "-o", cpp_lease_bin] + link)
                        if check(result.returncode == 0, "C++ lease guard consumer linked", output(result)[-600:]):
                            env = runtime_env(owner_dir)
                            result = run([cpp_lease_bin], env=env)
                            check(
                                result.returncode == 0, "C++ lease guard destroys then releases", output(result)[-600:]
                            )

                    if runtime_archive:
                        lease_host = os.path.join(owner_dir, "lease_host.cpp")
                        with open(lease_host, "w", encoding="utf-8") as handle:
                            handle.write("""#include "SKL/AMC/Support/LeaseRegistry.h"
#include "SKL/ABIX/Interface/Lease.h"

#include <map>
#include <memory>
#include <mutex>

namespace {
skl::amc::support::LeaseRegistry &host() {
    static skl::amc::support::LeaseRegistry instance;
    return instance;
}
std::mutex &host_mutex() {
    static std::mutex instance;
    return instance;
}
std::map<uint64_t, std::unique_ptr<skl::abix::poly::ModuleControl>> &module_map() {
    static std::map<uint64_t, std::unique_ptr<skl::abix::poly::ModuleControl>> instance;
    return instance;
}
abix_lease_api &host_api() {
    static abix_lease_api instance = host().make_api();
    return instance;
}
}   // namespace

extern "C" {
const abix_lease_api *amc_test_lease_api() { return &host_api(); }

abix_lease_registry *amc_test_lease_registry() {
    static abix_lease_registry *registry = nullptr;
    std::lock_guard<std::mutex> lock(host_mutex());
    if (registry == nullptr) host().create_registry(&registry);
    return registry;
}

uint64_t amc_test_lease_register(const char *name) {
    std::lock_guard<std::mutex> lock(host_mutex());
    auto control = std::make_unique<skl::abix::poly::ModuleControl>();
    control->name = name != nullptr ? name : "lease-test";
    if (host().register_module(*control) != ABIX_SUCCESS) return 0;
    const uint64_t id = control->id;
    module_map()[id] = std::move(control);
    return id;
}

int32_t amc_test_lease_unregister(uint64_t module) {
    std::lock_guard<std::mutex> lock(host_mutex());
    auto it = module_map().find(module);
    if (it == module_map().end()) return ABIX_ERROR_NOT_FOUND;
    const abix_status status = host().unregister_module(module);
    if (status == ABIX_SUCCESS) module_map().erase(it);
    return static_cast<int32_t>(status);
}

uint32_t amc_test_lease_count(uint64_t module) {
    std::lock_guard<std::mutex> lock(host_mutex());
    auto control = host().find_module(module);
    return control != nullptr ? ::skl::abix::poly::module_lease_count(*control) : 0;
}
}
""")
                        lease_host_lib = module_path(owner_dir, "lease_host")
                        result = run(
                            [cxx, "-std=c++17", "-shared", "-fPIC", "-O2", "-pthread", lease_host, "-o", lease_host_lib]
                            + include_flags
                            + [runtime_archive]
                            + runtime_link
                        )
                        if check(result.returncode == 0, "Rust lease host linked", output(result)[-500:]):
                            lease_rs = os.path.join(owner_dir, "lease_guard.rs")
                            with open(lease_rs, "w", encoding="utf-8") as handle:
                                handle.write("""#[path = "gen/amc_generated.rs"]
pub mod abix;

mod skl {
    pub use crate::abix;
}
use skl::abix::*;

use std::ffi::CString;

extern "C" {
    fn amc_module_set_instance(instance: u64);
    fn amc_test_lease_api() -> *const abix_lease_api;
    fn amc_test_lease_registry() -> *mut abix_lease_registry;
    fn amc_test_lease_register(name: *const core::ffi::c_char) -> u64;
    fn amc_test_lease_unregister(module: u64) -> i32;
    fn amc_test_lease_count(module: u64) -> u32;
    fn box_widget_make(value: i32) -> abix_owner_BoxWidget;
    fn box_widget_live() -> usize;
}

unsafe fn register(name: &str) -> u64 {
    let name = CString::new(name).expect("module name");
    amc_test_lease_register(name.as_ptr())
}

fn main() {
    unsafe {
        let api = amc_test_lease_api();
        let registry = amc_test_lease_registry();

        let module = register("rust_box_owner");
        assert_ne!(module, 0);
        amc_module_set_instance(module);
        {
            let guard = LeaseGuard::<OwnerOfBoxWidget>::acquire(api, registry, module, || {
                OwnerOfBoxWidget::from_raw(box_widget_make(7))
            })
            .expect("lease guard");
            assert!(guard.is_valid());
            assert_eq!(guard.owner().module_instance(), module);
            assert_eq!(box_widget_live(), 1);
            assert_eq!(amc_test_lease_count(module), 1);
            assert_eq!(amc_test_lease_unregister(module), ABIX_ERROR_BUSY);
        }
        assert_eq!(box_widget_live(), 0);
        assert_eq!(amc_test_lease_count(module), 0);
        assert_eq!(amc_test_lease_unregister(module), ABIX_SUCCESS);

        let module2 = register("rust_box_owner_2");
        assert_ne!(module2, 0);
        amc_module_set_instance(module2);
        let bad = LeaseGuard::<OwnerOfBoxWidget>::acquire(api, registry, module2, || {
            None::<OwnerOfBoxWidget>
        });
        assert!(bad.is_none());
        assert_eq!(amc_test_lease_count(module2), 0);
        assert_eq!(amc_test_lease_unregister(module2), ABIX_SUCCESS);

        let module3 = register("rust_box_owner_3");
        assert_ne!(module3, 0);
        amc_module_set_instance(module3);
        let acquire = (*api).acquire.expect("acquire");
        let mut lease = ABIX_LEASE_INVALID;
        assert_eq!(acquire((*api).host_context, registry, module3, &mut lease), ABIX_SUCCESS);
        let adopted = LeaseGuard::<OwnerOfBoxWidget>::adopt(
            api,
            registry,
            lease,
            OwnerOfBoxWidget::from_raw(box_widget_make(9)),
        )
        .expect("adopted");
        assert_eq!(box_widget_live(), 1);
        drop(adopted);
        assert_eq!(box_widget_live(), 0);
        assert_eq!(amc_test_lease_count(module3), 0);
        assert_eq!(amc_test_lease_unregister(module3), ABIX_SUCCESS);

        let module4 = register("rust_box_owner_4");
        assert_ne!(module4, 0);
        amc_module_set_instance(module4);
        let mut bad_api = *api;
        bad_api.abi_version = 2;
        let invalid = LeaseGuard::<OwnerOfBoxWidget>::acquire(&bad_api, registry, module4, || {
            None::<OwnerOfBoxWidget>
        });
        assert!(invalid.is_none());
        assert_eq!(amc_test_lease_count(module4), 0);
        assert_eq!(amc_test_lease_unregister(module4), ABIX_SUCCESS);

        let module5 = register("rust_box_owner_5");
        assert_ne!(module5, 0);
        amc_module_set_instance(module5);
        let panicked = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            let _ = LeaseGuard::<OwnerOfBoxWidget>::acquire(api, registry, module5, || {
                panic!("create panicked");
            });
        }));
        assert!(panicked.is_err());
        assert_eq!(amc_test_lease_count(module5), 0);
        assert_eq!(amc_test_lease_unregister(module5), ABIX_SUCCESS);
    }
    println!("lease guard rust: OK");
}
""")
                            lease_bin = os.path.join(owner_dir, exe("lease_guard_rust"))
                            link = ["-L", "native=" + owner_dir, "-l", "dylib=lease_host", "-l", "dylib=rust_box_owner"]
                            if sys.platform != "win32":
                                link += ["-C", "link-arg=-Wl,-rpath," + owner_dir]
                            result = run([rustc, "--edition", "2021", lease_rs, "-o", lease_bin] + link)
                            if check(
                                result.returncode == 0, "Rust lease guard consumer compiled", output(result)[-700:]
                            ):
                                env = runtime_env(owner_dir)
                                result = run([lease_bin], env=env)
                                check(
                                    result.returncode == 0 and "lease guard rust: OK" in output(result),
                                    "Rust lease guard destroys then releases",
                                    output(result)[-700:],
                                )

            owner_rs = os.path.join(owner_dir, "consumer.rs")
            with open(owner_rs, "w", encoding="utf-8") as handle:
                handle.write("""#[path = "gen/amc_generated.rs"]
pub mod abix;

mod skl {
    pub use crate::abix;
}
use skl::abix::*;

extern "C" {
    fn amc_module_set_instance(instance: u64);
}

fn main() {
    unsafe {
        amc_module_set_instance(0x4321);
        let owner = OwnerOfBoxWidget::from_raw(box_widget_make(7)).expect("owner");
        assert_eq!(owner.module_instance(), 0x4321);
        assert_eq!(box_widget_live(), 1);
        assert_eq!(box_widget_value(owner.into_raw()), 7);
        assert_eq!(box_widget_live(), 0);

        let mut owner = OwnerOfBoxWidget::from_raw(box_widget_make(9)).expect("owner");
        owner.destroy();
        assert_eq!(box_widget_live(), 0);
    }
    println!("owner box raii: OK");
}
""")
            owner_rs_bin = os.path.join(owner_dir, exe("consumer_rs"))
            link = ["-L", "native=" + owner_dir, "-l", "dylib=rust_box_owner"]
            if sys.platform != "win32":
                link += ["-C", "link-arg=-Wl,-rpath," + owner_dir]
            result = run([rustc, "--edition", "2021", owner_rs, "-o", owner_rs_bin] + link)
            if check(result.returncode == 0, "owner Box Rust consumer compiled", output(result)[-500:]):
                env = runtime_env(owner_dir)
                result = run([owner_rs_bin], env=env)
                check(
                    result.returncode == 0 and "owner box raii: OK" in output(result),
                    "owner handle RAII wrapper releases through destroy",
                    output(result)[-500:],
                )

            borrowed_rs = os.path.join(owner_dir, "borrowed_consumer.rs")
            with open(borrowed_rs, "w", encoding="utf-8") as handle:
                handle.write("""#[path = "gen/amc_generated.rs"]
pub mod abix;

mod skl {
    pub use crate::abix;
}
use skl::abix::*;

fn main() {
    let raw = unsafe { box_widget_make(7) };
    let mut borrowed = unsafe { core::ptr::read(&raw) };
    borrowed.mode = 0;
    {
        let borrowed_view =
            unsafe { BorrowedOwnerOfBoxWidget::from_raw(core::ptr::read(&borrowed)) }.expect("borrowed view");
        assert_eq!(borrowed_view.as_ref().map(|view| view.value), Some(7));
        drop(borrowed_view);
        assert_eq!(box_widget_live(), 1);
    }
    assert!(unsafe { OwnerOfBoxWidget::from_raw(borrowed) }.is_none());

    let mut raw = raw;
    raw.mode = 0;
    assert_eq!(unsafe { box_widget_value(raw) }, 0);
    println!("borrowed owner was rejected without abort");
}
""")
            borrowed_bin = os.path.join(owner_dir, exe("borrowed_consumer"))
            result = run([rustc, "--edition", "2021", borrowed_rs, "-o", borrowed_bin] + link)
            if check(result.returncode == 0, "borrowed owner consumer compiled", output(result)[-500:]):
                env = runtime_env(owner_dir)
                result = run([borrowed_bin], env=env)
                check(
                    result.returncode == 0 and "borrowed owner was rejected without abort" in output(result),
                    "owner handle parameter rejects borrowed mode without abort",
                    output(result)[-500:],
                )

        # Optional auto thunks: create = "auto" / destroy = "auto" synthesize
        # the Box::new and Box::from_raw pair, while [[owned]]/[[contract]]
        # still declare the policy.
        auto_dir = os.path.join(work, "auto")
        os.makedirs(auto_dir, exist_ok=True)
        shutil.copyfile(os.path.join(work, "rust_box_api.rs"), os.path.join(auto_dir, "rust_box_api.rs"))
        auto_config = os.path.join(auto_dir, "rust_box_auto.abic.toml")
        with open(auto_config, "w", encoding="utf-8") as handle:
            handle.write("""[package]
name = "rust_box_auto"
version = "0.1"

[[expose]]
output = "rust_box_auto.abix"
language = "rust"
files = ["rust_box_api.rs"]
symbols = ["BoxWidget", "box_widget_live"]

[[adapt]]
native = "Box"
target = "*mut BoxWidget"

[[owned]]
type = "BoxWidget"
create = "auto"
destroy = "auto"

[[contract]]
function = "box_widget_make"
returns = "owned"
release = "auto"

[[contract]]
function = "box_widget_value"
params = ["owned"]

[[rust.bring]]
function = "box_widget_make"
as = "box_widget_make"

[[rust.bring]]
function = "box_widget_value"
as = "box_widget_value"


[thunks]
output = "box_auto_thunks.rs"

""")
        result = run([str(amc), "build", "-c", auto_config, "-B", os.path.join(auto_dir, "out")])
        auto_artifact = os.path.join(auto_dir, "out", "rust_box_auto.abix")
        if check(
            result.returncode == 0 and os.path.isfile(auto_artifact),
            "auto create/destroy thunks build",
            output(result)[-600:],
        ):
            auto_thunks = open(os.path.join(auto_dir, "box_auto_thunks.rs"), encoding="utf-8").read()
            check(
                'export_name = "__amc_auto_create_BoxWidget"' in auto_thunks
                and "Box::into_raw(Box::new(value))" in auto_thunks,
                "auto create thunk is generated",
            )
            check(
                'export_name = "__amc_auto_destroy_BoxWidget"' in auto_thunks and "Box::from_raw(ptr)" in auto_thunks,
                "auto destroy thunk is generated",
            )
            auto_gen = os.path.join(auto_dir, "gen")
            result = run([str(amc), "generate", auto_artifact, "-l", "rust", "-o", auto_gen])
            if check(result.returncode == 0, "auto Box Rust projection generated", output(result)[-400:]):
                auto_projection = open(os.path.join(auto_gen, "amc_generated.rs"), encoding="utf-8").read()
                check("pub fn create(value: BoxWidget)" in auto_projection, "auto create keeps the value parameter")
                auto_root = os.path.join(auto_dir, "provider.rs")
                with open(auto_root, "w", encoding="utf-8") as handle:
                    handle.write('include!("rust_box_api.rs");\n')
                    handle.write('include!("box_auto_thunks.rs");\n')
                auto_provider = module_path(auto_dir, "rust_box_auto")
                result = run([rustc, "--edition", "2021", "--crate-type", "cdylib", auto_root, "-o", auto_provider])
                if check(result.returncode == 0, "auto Box provider compiled", output(result)[-500:]):
                    auto_consumer = os.path.join(auto_dir, "consumer.rs")
                    with open(auto_consumer, "w", encoding="utf-8") as handle:
                        handle.write("""#[path = "gen/amc_generated.rs"]
pub mod abix;

mod skl {
    pub use crate::abix;
}
use skl::abix::*;

fn main() {
    unsafe {
        let owned = OwnedBoxWidget::create(BoxWidget { value: 9 }).expect("create");
        assert_eq!(owned.as_ref().value, 9);
        drop(owned);
    }
    println!("rust box auto: OK");
}
""")
                    auto_bin = os.path.join(auto_dir, exe("consumer"))
                    link = ["-L", "native=" + auto_dir, "-l", "dylib=rust_box_auto"]
                    if sys.platform != "win32":
                        link += ["-C", "link-arg=-Wl,-rpath," + auto_dir]
                    result = run([rustc, "--edition", "2021", auto_consumer, "-o", auto_bin] + link)
                    if check(result.returncode == 0, "auto Box consumer compiled", output(result)[-500:]):
                        env = runtime_env(auto_dir)
                        result = run([auto_bin], env=env)
                        check(
                            result.returncode == 0 and "rust box auto: OK" in output(result),
                            "auto create/destroy pair runs",
                            output(result)[-500:],
                        )

        # API-10 / RS-06: a panic in the provider destructor must not unwind
        # across the C ABI. The generated destroy thunk contains it.
        shutil.copyfile(
            os.path.join(fixtures, "rust", "containers", "rust_box_panic.rs"), os.path.join(work, "rust_box_panic.rs")
        )
        panic_config = os.path.join(work, "box_panic.abic.toml")
        with open(panic_config, "w", encoding="utf-8") as handle:
            handle.write("""[package]
name = "rust_box_panic"
version = "0.1"

[[expose]]
output = "rust_box_panic.abix"
language = "rust"
files = ["rust_box_panic.rs"]
symbols = ["PanicWidget", "panic_widget_value"]

[[owned]]
type = "PanicWidget"
create = "auto"
destroy = "auto"


[thunks]
output = "box_panic_thunks.rs"

""")
        result = run([str(amc), "build", "-c", panic_config, "-B", os.path.join(work, "panic_out")])
        panic_artifact = os.path.join(work, "panic_out", "rust_box_panic.abix")
        if check(
            result.returncode == 0 and os.path.isfile(panic_artifact),
            "destroy-panic fixture builds",
            output(result)[-600:],
        ):
            panic_thunks = open(os.path.join(work, "box_panic_thunks.rs"), encoding="utf-8").read()
            check(
                "catch_unwind" in panic_thunks and "AssertUnwindSafe" in panic_thunks,
                "generated destroy thunk contains an unwind barrier",
            )
            panic_root = os.path.join(work, "panic_provider.rs")
            with open(panic_root, "w", encoding="utf-8") as handle:
                handle.write('include!("rust_box_panic.rs");\n')
                handle.write('include!("box_panic_thunks.rs");\n')
            panic_provider = module_path(work, "rust_box_panic")
            result = run([rustc, "--edition", "2021", "--crate-type", "cdylib", panic_root, "-o", panic_provider])
            if check(result.returncode == 0, "destroy-panic provider compiled", output(result)[-500:]):
                panic_consumer = os.path.join(work, "panic_consumer.rs")
                with open(panic_consumer, "w", encoding="utf-8") as handle:
                    handle.write("""use core::ffi::c_void;

extern "C" {
    fn panic_widget_make() -> *mut c_void;
    fn panic_widget_value(ptr: *const c_void) -> i32;
    fn __amc_auto_destroy_PanicWidget(ptr: *mut c_void);
}

fn main() {
    let ptr = unsafe { panic_widget_make() };
    assert!(!ptr.is_null());
    assert_eq!(unsafe { panic_widget_value(ptr) }, 5);
    unsafe { __amc_auto_destroy_PanicWidget(ptr) };
    println!("destroy panic was contained");
}
""")
                panic_bin = os.path.join(work, exe("panic_consumer"))
                link = ["-L", "native=" + work, "-l", "dylib=rust_box_panic"]
                if sys.platform != "win32":
                    link += ["-C", "link-arg=-Wl,-rpath," + work]
                result = run([rustc, "--edition", "2021", panic_consumer, "-o", panic_bin] + link)
                if check(result.returncode == 0, "destroy-panic consumer compiled", output(result)[-500:]):
                    env = runtime_env(work)
                    result = run([panic_bin], env=env)
                    check(
                        result.returncode == 0 and "destroy panic was contained" in output(result),
                        "destroy panic does not unwind across the FFI boundary",
                        output(result)[-700:],
                    )

        # A Box<dyn Trait> is a fat pointer and cannot use the thin owned handle.
        dyn_config = os.path.join(work, "box_dyn.abic.toml")
        with open(dyn_config, "w", encoding="utf-8") as handle:
            handle.write("""[package]
name = "rust_box_dyn"
version = "0.1"

[[expose]]
output = "rust_box_dyn.abix"
language = "rust"
files = ["rust_box_api.rs"]
symbols = ["BoxWidget", "box_widget_destroy", "box_widget_live"]

[[adapt]]
native = "Box"
target = "*mut BoxWidget"

[[rust.bring]]
function = "box_dyn_make"
as = "box_dyn_make"


[thunks]
output = "box_dyn_thunks.rs"

""")
        result = run([str(amc), "build", "-c", dyn_config, "-B", os.path.join(work, "box_dyn_out")])
        dyn_output = output(result)
        check(
            result.returncode != 0 and "fat pointer" in dyn_output,
            "Box<dyn Trait> is rejected as a fat pointer",
            dyn_output[-500:],
        )

        # Explicit means explicit: dropping [[owned]] or [[contract]] fails closed.
        no_owned = os.path.join(work, "no_owned.abic.toml")
        with open(config, encoding="utf-8") as handle:
            text = handle.read()
        text = text.replace(
            """[[owned]]
type = "BoxWidget"
create = "box_widget_make"
destroy = "box_widget_destroy"

""",
            "",
        )
        with open(no_owned, "w", encoding="utf-8") as handle:
            handle.write(text)
        result = run([str(amc), "build", "-c", no_owned, "-B", os.path.join(work, "no_owned_out")])
        no_owned_output = output(result)
        check(
            result.returncode != 0 and "requires [[owned]]" in no_owned_output,
            "Box mapping without [[owned]] fails closed",
            no_owned_output[-500:],
        )

        no_return_contract = os.path.join(work, "no_return_contract.abic.toml")
        with open(config, encoding="utf-8") as handle:
            text = handle.read()
        text = text.replace(
            """[[contract]]
function = "box_widget_make"
returns = "owned"
release = "box_widget_destroy"

""",
            "",
        )
        with open(no_return_contract, "w", encoding="utf-8") as handle:
            handle.write(text)
        result = run([str(amc), "build", "-c", no_return_contract, "-B", os.path.join(work, "no_return_contract_out")])
        no_return_output = output(result)
        check(
            result.returncode != 0 and 'returns = "owned"' in no_return_output,
            "Box return without an owned contract fails closed",
            no_return_output[-500:],
        )

        no_contract = os.path.join(work, "no_contract.abic.toml")
        with open(config, encoding="utf-8") as handle:
            text = handle.read()
        text = text.replace(
            """[[contract]]
function = "box_widget_value"
params = ["owned"]

""",
            "",
        )
        with open(no_contract, "w", encoding="utf-8") as handle:
            handle.write(text)
        result = run([str(amc), "build", "-c", no_contract, "-B", os.path.join(work, "no_contract_out")])
        no_contract_output = output(result)
        check(
            result.returncode != 0 and 'params[0] = "owned"' in no_contract_output,
            "Box parameter without an owned contract fails closed",
            no_contract_output[-500:],
        )

        if keep:
            print("  kept artifacts in " + work)
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)

    print("  %d passed, %d failed" % (passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

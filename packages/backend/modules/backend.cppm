// Native interface module for skl.amc.backend.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.backend;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.backend;

export import :backend_api;
export import :cpp_cpp_api;
export import :lua_lua_api;
export import :rust_rust_api;
export import :wasm_assemblyscriptguest_api;
export import :wasm_bridge_api;
export import :wasm_cguest_api;
export import :wasm_canonical_api;
export import :wasm_classify_api;
export import :wasm_contract_api;
export import :wasm_rustguest_api;
export import :wasm_typescriptguest_api;
export import :wasm_wasm_api;
export import :zig_zig_api;

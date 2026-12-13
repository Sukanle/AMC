// Native interface module for skl.amc.frontend.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.frontend;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.frontend;

export import :cpp_cpp_api;
export import :frontend_api;
export import :rust_rust_api;
export import :zig_builder_api;
export import :zig_zig_api;

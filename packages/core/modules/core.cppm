// Native interface module for skl.amc.core.
//
// The declarations are split into interface partitions (see
// tools/gen_native_core.py); this unit re-exports them so
// `import skl.amc.core;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.core;

export import :base;
export import :support;
export import :diagnostics;
export import :model;
export import :util;
export import :cli;

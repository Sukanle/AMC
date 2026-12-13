// Native interface module for skl.amc.platform.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.platform;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.platform;

export import :elf_api;
export import :symbol_api;

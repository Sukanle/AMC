// Native interface module for skl.amc.cli.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.cli;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.cli;

export import :cli_api;
export import :reflect_api;
export import :support_api;

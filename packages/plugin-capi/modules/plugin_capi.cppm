// Interface module for the C ABI package. The exported surface is the C header
// `SKL/AMC/Plugin/CAPI.h`; this module exists so the implementation unit can
// reuse the C++ modules without leaking them to a C consumer.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.plugin_capi;

export import skl.amc.plugin;
export import skl.amc.core;

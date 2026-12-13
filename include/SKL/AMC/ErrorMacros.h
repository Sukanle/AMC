// Macro-only: a module cannot export a macro, so the domain's code list
// lives in a header both the module and its consumers can include.
#pragma once

#include "SKL/AMC/Macros.h"

#define AMC_ERROR_LIST(X)                                                                                        \
    X(usage, 0X0001, "Invalid command-line usage.", ::skl::epcd::GenericCondition::invalid_argument)             \
    X(config, 0X0002, "Configuration could not be parsed.", ::skl::epcd::GenericCondition::invalid_argument)     \
    X(io, 0X0003, "I/O operation failed.", ::skl::epcd::GenericCondition::io_error)                              \
    X(provider, 0X0004, "Language provider failed.", ::skl::epcd::GenericCondition::protocol_error)              \
    X(format, 0X0005, "Artifact format is invalid.", ::skl::epcd::GenericCondition::invalid_argument)            \
    X(validation, 0X0006, "Artifact validation failed.", ::skl::epcd::GenericCondition::invalid_argument)        \
    X(compatibility, 0X0007, "ABI compatibility check failed.", ::skl::epcd::GenericCondition::invalid_argument) \
    X(internal, 0X0008, "Internal AMC error.", ::skl::epcd::GenericCondition::unknown)

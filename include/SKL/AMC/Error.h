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
#ifndef AMC_ERROR_IDENTITY_H
#define AMC_ERROR_IDENTITY_H

#include "SKL/AMC/Macros.h"
#include "SKL/EPCD/Core/StaticDomain.h"

#include <string>
#include <system_error>

namespace skl::amc {

// AMC owns this static error domain. Values are stable and must never be
// renumbered once released. EPCD reserves code 0 for Status success, so the
// domain only declares failure codes.
#include "SKL/AMC/ErrorMacros.h"

EPCD_DEFINE_STATIC_DOMAIN(AMCErr, ::skl::epcd::make_skl_domain(0X003, 0X0001), "AMC", AMC_ERROR_LIST);

// Compatibility spelling for AMC call sites.
using errc = AMCErr;

// Converts an OS/generic error to EPCD's built-in std-compatibility domain.
// The original numeric value is preserved; the AMC public API never exposes a
// raw std::error_code.
[[nodiscard]] constexpr skl::epcd::Error from_std_errc(std::errc value) noexcept {
    return skl::epcd::make_error(skl::epcd::domain::std_compat, static_cast<skl::epcd::ErrorValue>(value));
}

// Human-readable fallback text for an EPCD error. AMC-domain codes use the
// static table; std-compat codes use the platform's generic message.
[[nodiscard]] std::string error_message(const skl::epcd::Error &code);

// Registers the AMC static domain with EPCD's CategoryRegistry. Idempotent;
// also runs automatically when the library is loaded.
[[nodiscard]] bool register_errors() noexcept;
[[nodiscard]] bool errors_registered() noexcept;

}   // namespace skl::amc

#endif   // AMC_ERROR_IDENTITY_H

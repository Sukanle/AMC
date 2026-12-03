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
// `ChangeKind` naming lives in the format layer: Diagnostics, Query and the
// Pass compatibility report all render change kinds, and the diagnostics
// renderer sits below the ABI library. Keeping the definition here avoids a
// `format -> abi` edge, which a static archive tolerates but a shared library
// cannot.
#include "SKL/AMC/IR/Verify.h"

#include "SKL/AMC/IR/Reflect.h"

namespace skl::amc {

const char *change_kind_name(ChangeKind kind) { return reflect::enum_name(kind, "unknown"); }

}   // namespace skl::amc

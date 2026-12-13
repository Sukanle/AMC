## LJSON

AMC parses JSON through `skl.ljson` (LJSON 5.0.6 as a C++23 module), the `packages/ljson` member of https://github.com/Sukanle/LJSON. The previous vendored copy under `include/ljson/` and `src/ljson/` is gone; the only AMC code that sees the C interface is `src/SKL/AMC/Support/Json.cpp`, which imports `skl.mwrap.ljson`.

The package enables `json5-comments` so AMC's JSON accepts `//` and `/* */` comments. AMC's own validator rejects the remaining JSON5 extensions (hexadecimal numbers, `NaN`, `Infinity`) so the accepted language does not widen with the parser defaults.

LJSON itself is Apache-2.0 and vendors the upstream MIT-licensed ljson (https://github.com/lengjingzju/json); its package ships both license files.

## fmt

AMC uses the fmt library for text formatting in the toolchain. fmt is distributed under the MIT license.

Copyright (c) 2012 - present, Victor Zverovich and {fmt} contributors

See <https://github.com/fmtlib/fmt/blob/master/LICENSE> for the full license text.

## toml++

AMC uses toml++ for `.abic.toml` configuration parsing. toml++ is distributed under the MIT license.

Copyright (c) Mark Gillard and toml++ contributors

See <https://github.com/marzer/tomlplusplus/blob/master/LICENSE> for the full license text.

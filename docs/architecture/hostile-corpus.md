# Hostile header corpus

<p align="center">
  <a href="hostile-corpus_zh.md">中文</a> · English
</p>

The corpus answers a simple question before a low-level developer has to ask it: **what does AMC do with the headers I already have?**

It runs real public headers through `amc build`, not AMC-authored fixtures. Each case lands in one of three states:

- **supported** — the declared symbols build without an acknowledgement;
- **rejected** — fail-closed reports an unsupported construct and writes no artifact;
- **ignored** — the header builds only after an explicit `[[ignore]]` acknowledgement.

## Current matrix

Linux x86-64, system headers from Ubuntu 24.04. The exact header versions are whatever the distribution installed; a missing header makes that row SKIP.

| Header                      | Selected surface                                                              | Result    | Notes                                                                |
| --------------------------- | ----------------------------------------------------------------------------- | --------- | -------------------------------------------------------------------- |
| `zlib.h`                    | `z_stream`, `zlibVersion`, `inflate`, `deflate`                               | supported | opaque state pointer, function pointers, 64-bit sizes                |
| `sqlite3.h`                 | `sqlite3`, `sqlite3_open`, `sqlite3_close`, `sqlite3_exec`                    | supported | opaque database handle and callback parameters                       |
| `vulkan/vulkan_core.h`      | `VkInstance`, `VkDevice`, `VkPhysicalDeviceFeatures`, `vkCreateInstance`      | supported | handle typedefs, large plain structs and function pointers           |
| `png.h`                     | `png_struct`, `png_info`, `png_create_read_struct`, `png_destroy_read_struct` | supported | opaque structs, callback pointers and version macros                 |
| `openssl/ssl.h`             | `SSL`, `SSL_CTX`, `SSL_new`, `SSL_free`                                       | supported | opaque handles behind a large macro-heavy header                     |
| `linux/if.h`                | `ifreq`                                                                       | rejected  | anonymous and named unions; fail-closed without an acknowledgement   |
| `linux/if.h` + `[[ignore]]` | `ifreq`, `if_settings`                                                        | ignored   | union records become exact-size opaque blobs; fields are not exposed |

The `linux/if.h` row is the important one: it is not silently accepted. The first build stops with `unsupported ABI construct`, names the declaration and its source location, and writes no artifact. Signing off `ifreq` and `if_settings` lets the build proceed, but the accepted union types are stored as opaque layout blobs rather than guessed as flat structs.

## Run it

```bash
ctest --test-dir build -R amc-hostile-corpus-test --output-on-failure
```

The test writes `hostile-corpus.json` in the CTest working directory:

```json
{
  "cases": [
    { "name": "zlib", "header": "/usr/include/zlib.h", "status": "supported" },
    {
      "name": "linux-uapi-if",
      "status": "ignored",
      "ignores": ["ifreq", "if_settings"]
    }
  ]
}
```

The matrix is a support statement, not a compatibility promise: a header that is `supported` today can still produce a different `.abix` when its own layout changes. Use `amc diff` or `amc verify` for a specific frozen contract.

## Adding a case

Add a `Case` to `packages/tests/python/corpus/hostile_corpus_test.py`:

- use a real installed header and an explicit `symbols` list;
- choose `supported`, `rejected`, or `ignored` from observed behavior;
- for `ignored`, list the exact top-level declarations the project accepts;
- keep the note short and factual.

Do not auto-ignore every diagnostic. The matrix is meant to show what the project has consciously accepted, not to make every header green.

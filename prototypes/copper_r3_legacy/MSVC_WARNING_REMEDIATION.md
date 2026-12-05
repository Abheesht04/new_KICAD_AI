# Copper R4 — MSVC warning remediation batch

This batch consolidates the MSVC `/W4 /WX` failures reported while building the supplied R4 source archive. It keeps `/WX` enabled and does not define `_CRT_SECURE_NO_WARNINGS` or suppress individual warnings.

## Source corrections

| File | Reported diagnostic | Correction |
|---|---|---|
| `kicad_assets.c` | C4090 at the two `memset(stack, ...)` calls | Removed redundant clearing of the recursive inheritance stack. Both recursive walkers assign `stack[depth]` before descending, and only inspect entries below the current depth. |
| `tests/test_intent_pipeline.c` | C4310 on `(char)0xC0` and `(char)0x80` | Store the four malformed UTF-8 bytes in an `unsigned char` array and pass its byte view to the parser. This preserves the exact test bytes without out-of-range integer-to-signed-char casts. |
| `tests/test_engineering_loop.c` | C4996 on `strcpy` | Use an exact-size static fixture string, verify the destination array can hold it, and copy the bytes including the terminator with `memcpy`. |
| `copper_cli.c` | C4996 on `strcpy` | Copy the `NET=PURPOSE` argument using its measured length, `memcpy`, and an explicit NUL terminator. |

No public API, CLI syntax, engineering behavior, or warning policy changed.

## Regression coverage

`tests/check_msvc_source_hygiene.cmake` is registered as `test_msvc_source_hygiene`. It rejects unbounded CRT string/format functions already implicated in the build and direct narrowing of out-of-range hexadecimal constants to signed `char`.

## Verification performed in this environment

- GCC Debug: 25/25 CTests passed.
- Clang 17 Debug: 25/25 CTests passed.
- Clang 17 ASan + UBSan: 25/25 CTests passed.
- Clang-cl driver with `/W4 /WX` compiled all 79 project `.c` translation units (including test `.c` files), targeting the available Linux host headers. `topology_extract.c` was excluded because it is a header-like extraction artifact with `#pragma once`, not a CMake compilation unit.
- Source scan found no remaining `strcpy`, `strncpy`, `strcat`, `strncat`, `sprintf`, `vsprintf`, or `gets` calls and no direct signed-char casts of high-byte hex literals.

**Important limitation:** this environment does not contain Visual Studio 2026/MSVC or the Windows SDK. The Clang-cl check is a useful `/W4 /WX`-driver compatibility check but is not a native MSVC build. Run the exact Visual Studio 2026 build on Windows before treating Windows acceptance as complete.

## Windows verification

From `v2_src` in PowerShell, using a fresh or existing Visual Studio 18 2026 build directory:

```powershell
cmake --build build-vs2026 --config Debug --parallel
ctest --test-dir build-vs2026 -C Debug --output-on-failure
```

Expected CTest count for this archive: 25. Any new MSVC diagnostic should be fixed at its source; do not disable `/WX` or use `_CRT_SECURE_NO_WARNINGS` as a workaround.

# Copper Workbench — MSVC Secure CRT Compatibility Fix

## Purpose

Fix MSVC C4996 diagnostics promoted to errors by `/WX` in the Workbench modules.
This patch does not disable warnings and does not change engineering calculations,
input formats, checkpoint semantics, or acceptance rules.

## Apply

Extract this archive into the root of the existing `v2_src` directory and allow
the listed source files to replace their counterparts. Preserve relative paths.

Files:
- `workbench_stdio.h` (new): portable file-open and scanner selection helpers.
- `workbench_cli.c`: uses `fopen_s`/`fscanf_s` on MSVC, including destination
  buffer sizes for the two `%s` fields in the checkpoint header.
- `workbench_analysis.c`: routes file opens through `fopen_s` on MSVC and uses
  `sscanf_s` with an explicit destination size for the path identifier.
- `workbench_route.c`: routes file opens through `fopen_s` on MSVC and selects
  `sscanf_s` for numeric-only row parsing.

## Rebuild

From PowerShell in `v2_src`:

```powershell
cmake --build .\build --config Release --target copper --parallel
ctest --test-dir .\build -C Release --output-on-failure
python -m unittest discover -s tests -v
```

Then verify the executable includes Workbench:

```powershell
$exe = (Resolve-Path ".\build\Release\copper.exe").Path
& $exe workbench help
```

Do not add `_CRT_SECURE_NO_WARNINGS` globally. The secure CRT APIs are used only
for MSVC builds; non-MSVC builds continue to use the standard C functions.

## Validation performed for this patch

The three modified C translation units (`workbench_cli.c`,
`workbench_analysis.c`, and `workbench_route.c`) compile with GCC using
`-std=c17 -Wall -Wextra -Wpedantic -Werror`.

An MSVC build was not available in the patching environment; confirm it with the
Windows rebuild above.

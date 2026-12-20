> **Current status update — 2026-12-03:** The old 26-test count below is superseded. The current source registers 33 always-on CTests, all passing in the audited Linux GCC, Clang and ASan/UBSan configurations. See [`AUDIT_REPORT.md`](AUDIT_REPORT.md) and [`tests/TEST_INDEX.md`](tests/TEST_INDEX.md).

# R0/R1 integration history and current source pointer

This file originally contained instructions for an incremental R0/R1 overlay. Those instructions and old test counts are superseded. The current deliverable is a **full source snapshot**, not an overlay; see `README_INTEGRATION.md` for current integration and acceptance steps.

Current source status:

- R0 hygiene additions include the SPICE filesystem containment test, updated test index/bug registry, and regenerated whole-tree manifests.
- R1 connectivity uses a deterministic BVH broad phase and exact supported-geometry narrow phase. Filled KiCad zone-fill islands, the supported custom-pad primitive subset, cardinal trapezoid pads, finite-width arcs, and symbolic arc-to-arc crossing checks are represented.
- Unsupported geometry (including fractional arc circumcentres, custom-pad Beziers/unknown primitives, and non-cardinal trapezoid transformations) remains `UNVERIFIED`.
- DFM clearance is still partial; unsupported geometry coverage must not become a PASS.
- The current registered CTest suite has 26 tests. Latest isolated Linux results are GCC Debug 26/26, GCC ASan/UBSan with leak detection 26/26, and Clang Debug 26/26.
- Windows/MSVC and native KiCad 9.0.6 acceptance for this exact final source snapshot remain owner-side validation tasks.

The detailed current audit is in `ARC_CONNECTIVITY_UPDATE.md`, `AUDIT_REPORT.md`, and `R0_R4_REMAINING_AUDIT_AFTER_PATCH.md`.

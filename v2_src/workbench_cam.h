#ifndef COPPER_WORKBENCH_CAM_H
#define COPPER_WORKBENCH_CAM_H

/* Export KiCad fabrication files, parse the emitted Gerber/Excellon files,
 * and write a content-hashed readback report. The stage is intentionally
 * UNVERIFIED until Copper implements board-to-CAM geometric parity. */
int wb_cam_export_readback(const char *board_path, const char *kicad_cli,
                           const char *output_root, const char *report_path);

#endif

#ifdef NDEBUG
#undef NDEBUG
#endif
#include "gerber.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_standard_commands_and_polarity_snapshot(void) {
  static const char gerber[] =
      "%FSLAX26Y26*%\n"
      "%MOMM*%\n"
      "%ADD10C,0.500*%\n"
      "%TF.FileFunction,Copper,L1,Top*%\n"
      "%LPD*%\n"
      "D10*\n"
      "X00000000Y00000000D02*\n"
      "X01000000Y00000000D01*\n"
      "%LPC*%\n"
      "X01000000Y01000000D02*\n"
      "X02000000Y01000000D01*\n"
      "M02*\n";
  Arena arena;
  arena_init(&arena, 8192u);
  GerberFile file;
  GerberParseOptions options = {128u, 16u, 32u, 16u};
  GerberStatus status = gerber_parse(
      &arena, gerber, sizeof(gerber) - 1u, &options, &file);
  assert(status == GERBER_OK);
  assert(file.complete && file.terminated && file.format_valid);
  assert(file.units == GERBER_UNITS_MM);
  assert(file.object_count == 4u);
  assert(file.aperture_count == 1u);
  assert(file.apertures[0].width_nm == 500000);
  assert(file.attribute_count == 1u);
  assert(strcmp(file.file_function, "Copper,L1,Top") == 0);
  assert(file.attributes[0].sequence < file.objects[0].sequence);
  assert(file.objects[1].kind == GERBER_OBJECT_DRAW);
  assert(file.objects[1].polarity == GERBER_POLARITY_DARK);
  assert(file.objects[1].end.x == 1000000);
  assert(file.objects[1].end.y == 0);
  assert(file.objects[3].kind == GERBER_OBJECT_DRAW);
  assert(file.objects[3].polarity == GERBER_POLARITY_CLEAR);
  assert(file.objects[3].end.x == 2000000);
  arena_destroy(&arena);
}

static void test_missing_end_is_partial(void) {
  static const char gerber[] =
      "%FSLAX26Y26*%\n%MOMM*%\n%ADD10C,0.5*%\nD10*\n"
      "X00000000Y00000000D02*\nX01000000Y00000000D01*\n";
  Arena arena;
  arena_init(&arena, 4096u);
  GerberFile file;
  GerberStatus status = gerber_parse(&arena, gerber, sizeof(gerber) - 1u,
                                     NULL, &file);
  assert(status == GERBER_PARTIAL);
  assert(!file.terminated && !file.complete);
  assert(file.issue_count != 0u);
  arena_destroy(&arena);
}

static void test_region_is_a_closed_contour_without_aperture(void) {
  static const char gerber[] =
      "%MOMM*%\n%FSLAX26Y26*%\n"
      "G36*\n"
      "X00000000Y00000000D02*\n"
      "X01000000Y00000000D01*\n"
      "X01000000Y01000000D01*\n"
      "X00000000Y00000000D01*\n"
      "G37*\nM02*\n";
  Arena arena;
  arena_init(&arena, 8192u);
  GerberFile file;
  GerberStatus status = gerber_parse(
      &arena, gerber, sizeof(gerber) - 1u, NULL, &file);
  assert(status == GERBER_OK);
  assert(file.complete && file.object_count == 6u);
  assert(file.objects[1].kind == GERBER_OBJECT_MOVE);
  assert(file.objects[2].kind == GERBER_OBJECT_REGION_EDGE);
  assert(file.objects[5].kind == GERBER_OBJECT_REGION_END);
  arena_destroy(&arena);
}

static void test_aperture_transform_state_is_snapshotted(void) {
  static const char gerber[] =
      "%FSLAX26Y26*%\n%MOMM*%\n%ADD10C,0.500*%\n"
      "%LMX*%\n%LR45*%\n%LS2.0*%\nD10*\n"
      "X00000000Y00000000D02*\n"
      "X01000000Y00000000D03*\n"
      "%LMN*%\n%LR0*%\n%LS1.0*%\n"
      "X02000000Y00000000D03*\nM02*\n";
  Arena arena;
  arena_init(&arena, 8192u);
  GerberFile file;
  GerberStatus status = gerber_parse(
      &arena, gerber, sizeof(gerber) - 1u, NULL, &file);
  assert(status == GERBER_OK);
  assert(file.object_count == 3u);
  assert(file.objects[1].transform.mirror_x);
  assert(!file.objects[1].transform.mirror_y);
  assert(file.objects[1].transform.rotation_mdeg == 45000);
  assert(file.objects[1].transform.scale_ppm == INT64_C(2000000));
  assert(!file.objects[2].transform.mirror_x);
  assert(file.objects[2].transform.rotation_mdeg == 0);
  assert(file.objects[2].transform.scale_ppm == INT64_C(1000000));
  arena_destroy(&arena);
}

static void test_invalid_aperture_transform_is_rejected(void) {
  static const char invalid_mirror[] =
      "%FSLAX26Y26*%\n%MOMM*%\n%LMZ*%\nM02*\n";
  Arena arena;
  arena_init(&arena, 4096u);
  GerberFile file;
  assert(gerber_parse(&arena, invalid_mirror,
                      sizeof(invalid_mirror) - 1u, NULL, &file) ==
         GERBER_ERR_FORMAT);
  arena_destroy(&arena);

  static const char invalid_scale[] =
      "%FSLAX26Y26*%\n%MOMM*%\n%LS0*%\nM02*\n";
  arena_init(&arena, 4096u);
  assert(gerber_parse(&arena, invalid_scale,
                      sizeof(invalid_scale) - 1u, NULL, &file) ==
         GERBER_ERR_RANGE);
  arena_destroy(&arena);
}

static void test_non_whitespace_after_m02_is_rejected(void) {
  static const char gerber[] =
      "%FSLAX26Y26*%\n%MOMM*%\nM02*\nG04 trailing command*\n";
  Arena arena;
  arena_init(&arena, 4096u);
  GerberFile file;
  assert(gerber_parse(&arena, gerber, sizeof(gerber) - 1u, NULL, &file) ==
         GERBER_ERR_FORMAT);
  arena_destroy(&arena);
}

int main(void) {
  test_standard_commands_and_polarity_snapshot();
  test_region_is_a_closed_contour_without_aperture();
  test_missing_end_is_partial();
  test_aperture_transform_state_is_snapshotted();
  test_invalid_aperture_transform_is_rejected();
  test_non_whitespace_after_m02_is_rejected();
  puts("Copper Gerber parser tests: PASS");
  return 0;
}

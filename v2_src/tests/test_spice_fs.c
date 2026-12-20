#define _POSIX_C_SOURCE 200809L
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "copper_spice_fs.h"
#include "filesystem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef COPPER_TEST_SOURCE_DIR
#define COPPER_TEST_SOURCE_DIR "."
#endif

#ifndef _WIN32
#include <unistd.h>
#endif

static void write_text(const char *path, const char *text) {
  assert(path != NULL && text != NULL);
  assert(fs_write_file_atomic_replace(path, text, strlen(text)) == FS_OK);
}

static void join_path(char *out, size_t capacity, const char *base,
                      const char *name) {
  assert(fs_path_join(out, capacity, base, name) == FS_OK);
}

static void test_include_root_containment(void) {
  char current[FS_PATH_MAX];
  char base[FS_PATH_MAX];
  char root[FS_PATH_MAX];
  char inside[FS_PATH_MAX];
  char outside[FS_PATH_MAX];
  char deck[FS_PATH_MAX];
  char symlink_path[FS_PATH_MAX];
  Arena arena;
  CspNetlist netlist;
  size_t error_line = 0u;

  assert(fs_get_current_directory(current, sizeof(current)) == FS_OK);
  join_path(base, sizeof(base), current, "copper_spice_fs_regression");
  (void)fs_remove_tree(base);
  join_path(root, sizeof(root), base, "root");
  assert(fs_create_directories(root) == FS_OK);
  join_path(inside, sizeof(inside), root, "inside.inc");
  join_path(outside, sizeof(outside), base, "outside.inc");
  join_path(deck, sizeof(deck), root, "valid.cir");
  join_path(symlink_path, sizeof(symlink_path), root, "outside_link.inc");

  write_text(inside, "RIN n1 0 1k\n");
  write_text(outside, "ROUT n2 0 1k\n");
  write_text(deck, "valid root include\n.include \"inside.inc\"\nR1 n1 0 10k\n");

  arena_init(&arena, 16384u);
  memset(&netlist, 0, sizeof(netlist));
  assert(csp_parse_file_in_root(&arena, deck, root, &netlist,
                                &error_line) == CSP_OK);
  assert(netlist.element_count == 2u);
  arena_destroy(&arena);

  /* A lexical parent traversal must not read a sibling of the allowed root. */
  write_text(deck, "relative escape\n.include \"../outside.inc\"\nR1 n1 0 10k\n");
  arena_init(&arena, 16384u);
  memset(&netlist, 0, sizeof(netlist));
  assert(csp_parse_file_in_root(&arena, deck, root, &netlist,
                                &error_line) != CSP_OK);
  arena_destroy(&arena);

  /* Absolute include paths outside the root are rejected as well. */
  char absolute_deck[FS_PATH_MAX + 128u];
  int written = snprintf(absolute_deck, sizeof(absolute_deck),
                         "absolute escape\n.include \"%s\"\nR1 n1 0 10k\n",
                         outside);
  assert(written > 0 && (size_t)written < sizeof(absolute_deck));
  write_text(deck, absolute_deck);
  arena_init(&arena, 16384u);
  memset(&netlist, 0, sizeof(netlist));
  assert(csp_parse_file_in_root(&arena, deck, root, &netlist,
                                &error_line) != CSP_OK);
  arena_destroy(&arena);

#ifndef _WIN32
  /* Physical resolution must reject a symlink that escapes the root. */
  assert(symlink(outside, symlink_path) == 0);
  write_text(deck, "symlink escape\n.include \"outside_link.inc\"\nR1 n1 0 10k\n");
  arena_init(&arena, 16384u);
  memset(&netlist, 0, sizeof(netlist));
  assert(csp_parse_file_in_root(&arena, deck, root, &netlist,
                                &error_line) != CSP_OK);
  arena_destroy(&arena);
#endif

  assert(fs_remove_tree(base) == FS_OK);
}

#ifdef _WIN32
static void test_directory_creation_near_max_path(void) {
  char current[FS_PATH_MAX];
  char root[FS_PATH_MAX];
  char target[FS_PATH_MAX];
  char segment[256];
  const size_t target_length = 252u; /* MAX_PATH (260) minus 8. */

  assert(fs_get_current_directory(current, sizeof(current)) == FS_OK);
  join_path(root, sizeof(root), current,
            "copper_win32_directory_boundary_regression");
  size_t root_length = strlen(root);
  if (root_length + 2u < target_length) {
    size_t segment_length = target_length - root_length - 1u;
    assert(segment_length < sizeof(segment));
    memset(segment, 'd', segment_length);
    segment[segment_length] = '\0';
    join_path(target, sizeof(target), root, segment);
  } else {
    /* A deeply nested checkout may already exceed the boundary. */
    memcpy(target, root, root_length + 1u);
  }
  assert(strlen(target) >= 248u); /* MAX_PATH (260) minus 12. */

  (void)fs_remove_tree(root);
  assert(fs_create_directories(target) == FS_OK);
  assert(fs_directory_exists(target));
  assert(fs_remove_tree(root) == FS_OK);
}

static void test_long_path_atomic_write(void) {
  char current[FS_PATH_MAX];
  char root[FS_PATH_MAX];
  char nested[FS_PATH_MAX];
  char next[FS_PATH_MAX];
  char output[FS_PATH_MAX];
  void *data = NULL;
  size_t size = 0u;
  const char payload[] = "Copper long-path atomic write regression\n";

  assert(fs_get_current_directory(current, sizeof(current)) == FS_OK);
  join_path(root, sizeof(root), current, "copper_win32_long_path_regression");
  (void)fs_remove_tree(root);
  assert(fs_create_directories(root) == FS_OK);
  memcpy(nested, root, strlen(root) + 1u);

  /* Force the generated destination beyond classic MAX_PATH while staying
   * inside the filesystem module's documented UTF-8 path capacity. */
  for (size_t i = 0u; i < 7u; ++i) {
    char segment[64];
    int written = snprintf(segment, sizeof(segment),
                           "segment_%02zu_abcdefghijklmnopqrstuvwxyz", i);
    assert(written > 0 && (size_t)written < sizeof(segment));
    join_path(next, sizeof(next), nested, segment);
    assert(fs_create_directories(next) == FS_OK);
    memcpy(nested, next, strlen(next) + 1u);
  }
  assert(strlen(nested) > 260u);
  join_path(output, sizeof(output), nested, "generated_asset.kicad_mod");

  assert(fs_write_file_atomic_replace(output, payload, sizeof(payload) - 1u) ==
         FS_OK);
  assert(fs_read_file(output, &data, &size) == FS_OK);
  assert(size == sizeof(payload) - 1u);
  assert(memcmp(data, payload, size) == 0);
  free(data);
  assert(fs_remove_tree(root) == FS_OK);
}
#endif

int main(void) {
  test_include_root_containment();
#ifdef _WIN32
  test_directory_creation_near_max_path();
  test_long_path_atomic_write();
#endif
  puts("Copper SPICE include-root tests passed.");
  return 0;
}

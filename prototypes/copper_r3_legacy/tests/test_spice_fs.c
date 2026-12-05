#define _POSIX_C_SOURCE 200809L
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "copper_spice_fs.h"
#include "filesystem.h"

#include <assert.h>
#include <stdio.h>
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

int main(void) {
  test_include_root_containment();
  puts("Copper SPICE include-root tests passed.");
  return 0;
}

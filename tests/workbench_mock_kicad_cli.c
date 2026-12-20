#include "filesystem.h"

#include <stdio.h>
#include <string.h>

static int option_value(int argc, char **argv, const char *name,
                        const char **out) {
  for (int i = 1; i + 1 < argc; ++i) {
    if (strcmp(argv[i], name) == 0) {
      *out = argv[i + 1];
      return 1;
    }
  }
  return 0;
}

int main(int argc, char **argv) {
  const char *output = NULL;
  if (argc < 4 || strcmp(argv[1], "pcb") != 0 ||
      strcmp(argv[2], "export") != 0 ||
      !option_value(argc, argv, "--output", &output) || !output)
    return 64;
  if (!fs_directory_exists(output) && fs_create_directories(output) != FS_OK)
    return 2;

  char path[FS_PATH_MAX];
  if (strcmp(argv[3], "gerbers") == 0) {
    static const char content[] =
        "%FSLAX26Y26*%\n"
        "%MOMM*%\n"
        "%ADD10C,0.500*%\n"
        "%TF.FileFunction,Copper,L1,Top*%\n"
        "D10*\n"
        "X00000000Y00000000D02*\n"
        "X01000000Y00000000D01*\n"
        "M02*\n";
    if (fs_path_join(path, sizeof(path), output, "F_Cu.gbr") != FS_OK ||
        fs_write_file_atomic_exclusive(path, content, sizeof(content) - 1u) != FS_OK)
      return 3;
    return 0;
  }
  if (strcmp(argv[3], "drill") == 0) {
    static const char content[] =
        "M48\n"
        "METRIC\n"
        "T1C0.800\n"
        "%\n"
        "T1\n"
        "X10.000Y10.000\n"
        "M30\n";
    if (fs_path_join(path, sizeof(path), output, "PTH.drl") != FS_OK ||
        fs_write_file_atomic_exclusive(path, content, sizeof(content) - 1u) != FS_OK)
      return 4;
    return 0;
  }
  return 64;
}

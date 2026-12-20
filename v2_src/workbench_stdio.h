#ifndef COPPER_WORKBENCH_STDIO_H
#define COPPER_WORKBENCH_STDIO_H

#include <stdio.h>

/* Keep the workbench portable while satisfying MSVC's secure-CRT policy.
 * Do not disable C4996 globally: use the Microsoft secure entry points only
 * on MSVC and retain the standard C functions on other toolchains. */
static inline FILE *wb_fopen(const char *path, const char *mode) {
  FILE *file = NULL;
#if defined(_MSC_VER)
  if (fopen_s(&file, path, mode) != 0)
    return NULL;
#else
  file = fopen(path, mode);
#endif
  return file;
}

#if defined(_MSC_VER)
#define WB_FSCANF fscanf_s
#define WB_SSCANF sscanf_s
/* Secure CRT requires a destination capacity for every %c conversion too. */
#define WB_SCAN_CHAR_BUFFER_SIZE(pointer) , (unsigned)sizeof(*(pointer))
#else
#define WB_FSCANF fscanf
#define WB_SSCANF sscanf
#define WB_SCAN_CHAR_BUFFER_SIZE(pointer)
#endif

#endif /* COPPER_WORKBENCH_STDIO_H */

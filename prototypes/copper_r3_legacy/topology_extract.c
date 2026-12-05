#pragma once

#include <stdint.h>

typedef struct {
  const char *get_string;
  uint32_t line_length; // to get the length of the line in a json file
  const char *space;
  uint32_t arr_for_getting_design_info[];
} extractor;

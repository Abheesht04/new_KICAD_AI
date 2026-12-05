#pragma once

#include <stdint.h>

enum TrackTopo {

  Extraction_Recgnized,

  NULL_TOPOLOGY,

  // add as we go

};

typedef struct {
  char const *actual_string;
  uint32_t numbers[];

} EF;

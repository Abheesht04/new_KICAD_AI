#include "pcb_physics.h"

bool copper_pcb_physics_pico_ohm_to_ohm(
    uint64_t resistance_pico_ohm, double *out_resistance_ohm) {
    if (out_resistance_ohm == NULL)
        return false;
    /* UINT64_MAX pOhm is below 1.85e7 ohm, so this conversion is finite. */
    *out_resistance_ohm = (double)resistance_pico_ohm * 1.0e-12;
    return true;
}

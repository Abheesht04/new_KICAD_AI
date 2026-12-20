#ifndef COPPER_KICAD_ACCEPTANCE_H
#define COPPER_KICAD_ACCEPTANCE_H
#include <stdbool.h>
#include <stddef.h>
/* Reconcile only explicitly marked NC pins on an unrouted board. Netlist must
 * be freshly exported by KiCad from the supplied schematic (kicadsexpr). */
int copper_reconcile_nc(const char *board,const char *sch,const char *netlist,const char *output);
/* Strict finding-count gate. Does not attest report freshness, invocation
 * flags or disabled project checks; caller must retain those as evidence. */
int copper_check_kicad_reports(const char *erc,const char *drc,bool require_parity);
#endif

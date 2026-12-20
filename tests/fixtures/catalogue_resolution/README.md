# Catalogue-resolution KiCad fixture

The `kicad/symbols/Device.kicad_sym` and
`project/local_symbols/Device.kicad_sym` files contain the single `Device:R`
symbol definition embedded in the owner-supplied KiCad 9.0.6 production
schematic used during the Copper R4 audit.

The `kicad/footprints/Resistor_SMD.pretty/R_0603_1608Metric.kicad_mod` file is
the matching stock KiCad 9.0.6 resistor footprint supplied from the owner's
installed library. The R4 reproducibility fixture uses this complete footprint
rather than a reduced pad-only stand-in. This matters because KiCad's DRC
compares the embedded board footprint with the installed library definition;
a synthetic footprint under the stock `Resistor_SMD` identifier correctly
triggers `lib_footprint_mismatch` warnings.

The fixture contains only the individual symbol and footprint entries needed
by tests, not a complete KiCad library collection.

The symbol entry is identified as `Device:R`. Its library-level Footprint
property is intentionally empty, and its `ki_fp_filters` search filter is
`R_*`. A concrete component may still select an explicit footprint (for
example, the catalogue's `Resistor_SMD:R_0603_1608Metric` mapping); a wildcard
filter is not a package assignment and must not be converted into one by
inference.

## Attribution and license

Source: KiCad schematic symbol libraries, `Device:R`, KiCad community project.
Reference: <https://www.kicad.org/libraries/> and
<https://www.kicad.org/libraries/license/>.

The KiCad library data are licensed under Creative Commons Attribution-ShareAlike
4.0 International (CC BY-SA 4.0), with the KiCad Libraries Exception. The
exception states that generated electronic designs and files using the library
data are not required to be relicensed under CC BY-SA solely because they use
that data. Redistribution of library material or parts of a library collection
requires compliance with the library license and retention of attribution and
license information. See `KICAD_LIBRARY_LICENSE.txt` in this directory and the
official KiCad license page for the complete current terms.

This fixture contains only the individual symbol and footprint entries needed
by tests. It is not a complete or official KiCad distribution and is not
endorsed by KiCad.

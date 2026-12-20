# Copper STM32G0B1 Dev Board — Rev A Engineering Definition

**Status:** architecture candidate; not yet a schematic, PCB, or manufacturing release.

**Working baseline:** user-supplied `v2_src(7).zip`, which the user reports passed 50/50 Windows CTest tests. This design definition does not modify the Copper source tree.

## 1. Target MCU

| Field | Target |
|---|---|
| Manufacturer | STMicroelectronics |
| Exact MPN | `STM32G0B1CBT6` |
| JLCPCB/LCSC | `C2847904` |
| Package | LQFP-48, 7 × 7 mm, 0.5 mm pitch |
| Pinout variant | GP — not the N variant |
| CPU | Arm Cortex-M0+, up to 64 MHz |
| Flash | 128 KB |
| SRAM | 144 KB total; 128 KB with hardware parity |
| Supply | 1.7–3.6 V |
| KiCad symbol candidate | `MCU_ST_STM32G0:STM32G0B1C_B-C-E_Tx` |
| KiCad footprint candidate | `Package_QFP:LQFP-48_7x7mm_P0.5mm` |

The device is active/in volume production according to ST's product page. JLCPCB currently lists the exact MPN as C2847904, LQFP-48(7x7), and Extended assembly class. Availability, quantity and price are volatile; no stock or price is snapshotted in Copper's catalogue.

**Variant warning:** DS13560 Figure 5 distinguishes the GP and N pinouts. For LQFP48, pins 30 and 31 are PC6 and PC7 on GP, but VSS and VDDIO2 on N. Do not substitute an `...N` device or N pin map.

## 2. Compiler-compatible KiCad asset plan

Copper's current native KiCad compiler v1 only supports single-unit symbols and does not resolve symbols that rely on KiCad's `extends` inheritance. The device-specific `STM32G0B1CBTx` library symbol extends `STM32G0B1C_B-C-E_Tx`; therefore this initial catalogue record references the single-unit base symbol directly:

`MCU_ST_STM32G0:STM32G0B1C_B-C-E_Tx`

The component value/MPN remains `STM32G0B1CBT6`; the generic symbol name is not the orderable part identity. The footprint candidate is `Package_QFP:LQFP-48_7x7mm_P0.5mm`.

The uploaded source ZIP does not include the production KiCad symbol/footprint libraries. Validate both against the local KiCad installation before using this record in a compiled schematic. The catalogue pin map is currently marked UNVERIFIED pending that check.

## 3. Initial board function

The first revision should be a practical, low-risk development board, not a feature-maximal carrier.

### Included functions

- USB-C 5 V power input; no USB Power Delivery in Rev A.
- On-board 3.3 V regulator and power-good/test points.
- MCU native USB full-speed D+/D− routed to the USB connector through ESD protection.
- SWD programming/debug header: VTref, SWDIO, SWCLK, NRST and GND.
- UART2 header for external USB-UART adapter.
- I²C1 header and SPI1 header.
- Two general-purpose expansion headers exposing spare GPIO/ADC-capable pins, 3V3 and GND.
- Reset button, boot-mode strap, user button and user LED.
- Four mechanical mounting holes; SMT assembly on top side, through-hole headers may be hand-fitted.

### Initial signal allocation

| Function | MCU signal | LQFP48 pin | Notes |
|---|---|---:|---|
| USB D− | PA11 | 33 | DS13560 labels PA11 [PA9]; additional function USB_DM |
| USB D+ | PA12 | 34 | DS13560 labels PA12 [PA10]; additional function USB_DP |
| SWDIO | PA13 | 35 | SW debug function after reset |
| SWCLK / BOOT0 | PA14-BOOT0 | 36 | Shared pin; boot strap must not prevent SWD access |
| NRST | PF2-NRST | 10 | External reset switch/header |
| UART2 TX | PA2 | 13 | USART2_TX alternate function |
| UART2 RX | PA3 | 14 | USART2_RX alternate function |
| SPI1 SCK | PA5 | 16 | SPI1_SCK alternate function |
| SPI1 MISO | PA6 | 17 | SPI1_MISO alternate function |
| SPI1 MOSI | PA7 | 18 | SPI1_MOSI alternate function |
| I²C1 SCL | PB6 | 45 | I2C1_SCL alternate function |
| I²C1 SDA | PB7 | 46 | I2C1_SDA alternate function |
| User LED candidate | PB8 | 47 | Confirm pin loading and avoid conflict with I²C1 SCL if I²C1 is exposed |
| User button candidate | PC13 | 1 | Use as an input; do not use PC13–PC15 as LED/current-source outputs due low-current restriction |

These assignments are the candidate default, not an immutable pinout. The alternate-function table and all peripheral remaps must be checked again when the schematic is finalized.

## 4. Power architecture — candidate, requires component-level closure

### Input

- USB-C VBUS supplies nominal 5 V.
- Configure the receptacle as a sink with the required CC pull-downs (nominal 5.1 kΩ on CC1 and CC2); no PD negotiation in Rev A.
- Provide input protection and a clearly defined board current budget. Do not infer available current from the connector's current rating.
- Do not claim 500 mA or 2 A load capability until source-current behavior, protection, copper loss and regulator thermals have been checked.

### 3.3 V conversion candidate

Candidate buck IC: `AP63203WU-7` (JLCPCB C780769). Its datasheet's AP63203 application values include a 3.9 µH inductor, 10 µF input capacitor, two 22 µF output capacitors and 100 nF bootstrap capacitor. Candidate inductor: `Bourns SRN6028-3R9M` (JLCPCB C2046441).

These are component candidates, not yet a verified BOM. Before placement, validate the inductor datasheet/current rating and DCR; validate capacitor voltage rating and effective capacitance under DC bias; check the switch-node and power-loop layout against the regulator datasheet. The regulator's 2 A IC rating is not a board output-current promise. The two-layer/1 oz starter board must be thermally and electrically budgeted for its actual use case.

### MCU supply pins

- Pin 6 VDD/VDDA is the main supply.
- Pin 7 VSS/VSSA is ground.
- Pin 5 VREF+ must satisfy the datasheet relationship to VDDA; at VDDA ≥ 2 V, VREF+ must be between 2 V and VDDA.
- Pin 4 VBAT: connect to the main supply if no backup battery is fitted, as recommended by ST AN5096; a battery option is out of scope for Rev A.
- Follow ST AN5096 Rev 4 decoupling guidance: 100 nF + 4.7 µF on the VDD/VDDA supply and 100 nF + 1 µF on VREF+. Place the capacitors very close to the relevant pins/return path.

Do not wire VREF+ or the supply pins from symbol appearance alone. Verify the exact package pin names and power scheme against DS13560 and AN5096.

## 5. Clock, reset and boot

- Prefer the internal HSI16/PLL and HSI48 clock options for the first revision; the device supports crystal-less USB FS. Firmware must configure HSI48/CRS correctly for USB operation and verify it on hardware.
- Do not add HSE or LSE crystals unless a measured timing/RTC requirement justifies the extra parts and layout.
- Bring NRST (PF2, pin 10) to the reset button and SWD header. Confirm pull-up/capacitor values against AN5096 and the target programming tool.
- Preserve PA14-BOOT0's dual SWCLK/BOOT0 use. Define the reset-time strap default explicitly and ensure the boot switch/jumper cannot hold SWCLK in a way that makes SWD inaccessible.

## 6. USB data path

- Route PA11/USB_DM and PA12/USB_DP as a pair from the MCU to the USB-C receptacle.
- Add a low-capacitance USB ESD protection device near the connector. `USBLC6-2SC6` (JLCPCB C7519) is a candidate; verify its pin-to-pad map and layout in the exact KiCad footprint before use.
- The exact USB-C receptacle and its PCB land pattern are NOT selected yet. `TYPE-C-31-M-12` / C165948 is only a candidate. A known discrepancy exists between some older KiCad library footprint definitions and newer recommended pad geometry; do not use it without comparing the installed `.kicad_mod` against the manufacturer's current mechanical drawing.
- The USB pair's route geometry/stackup and protection placement require electrical/layout review. Copper's current flow does not prove controlled impedance or USB signal integrity.

## 7. Fabrication target

| Item | Initial target |
|---|---|
| Layers | 2 copper layers |
| Material | FR-4 |
| Finished thickness | 1.6 mm (confirm available JLC stackup) |
| Copper | 1 oz outer layers (confirm actual JLC profile) |
| Surface finish | ENIG or lead-free HASL; select after assembly pad review |
| Assembly | SMT top side; through-hole headers may be unassembled |
| Design rule profile | Copper's explicit JLCPCB two-layer profile, reviewed against current JLC capability data |

Do not design exactly at advertised manufacturing minima. Use a margin for tracks, clearances, drills, annular rings, copper-to-edge and solder-mask openings. Zones must be refilled before KiCad DRC. Gerbers and drill files must be regenerated from the final board and read back before release.

## 8. Release evidence required

1. Datasheet-backed MCU identity and current errata review (ES0548 Rev 4).
2. Exact local KiCad symbol and footprint identity/hash; 48/48 symbol-pin-to-pad parity.
3. Fully resolved component catalogue for every fitted part; supplier identity and assembly class separated from electrical truth.
4. ERC on the full schematic; no hidden or implicitly unconnected pins.
5. Netlist/schematic/PCB parity and explicit no-connect inventory.
6. Placement/courtyard legality and routed connectivity.
7. KiCad DRC on refilled zones using the selected JLC profile.
8. USB/power engineering review; MNA only for supported analog models and not a claim of MCU firmware/USB protocol correctness.
9. BOM with exact LCSC identities and CPL with checked centroids, rotations and board side.
10. Gerber/Excellon export, parser readback and artifact-to-board comparison.
11. Independent engineer sign-off and, after fabrication, physical bring-up: supply rails/current, SWD flash/debug, reset/boot, UART, GPIO, USB enumeration and thermal behavior.

## 9. Explicit blockers before schematic generation

- **KiCad asset closure:** validate the symbol and footprint from the user's installed KiCad libraries. The current archive has test fixtures only, not production libraries.
- **USB connector:** select a specific connector whose current manufacturer drawing matches the KiCad footprint.
- **Power BOM:** validate the AP63203, inductor and MLCCs against manufacturer datasheets and the actual current/thermal budget.
- **Passives / buttons / headers:** select orderable LCSC identities or explicitly mark hand-fitted parts; validate symbol, footprint, value and pad mapping.
- **Pin allocation:** confirm all expansion-header pins and ensure no peripheral conflicts.
- **Boot/reset:** approve the BOOT0/SWCLK strap and NRST circuit.

## Primary references

- ST STM32G0B1xB/xC/xE datasheet DS13560 Rev 6: https://www.st.com/resource/en/datasheet/stm32g0b1cb.pdf (especially Figure 5, pp. 38–39; Table 12 and alternate-function tables).
- ST product page: https://www.st.com/en/microcontrollers-microprocessors/stm32g0b1cb.html
- ST hardware-development application note AN5096 Rev 4: https://www.st.com/resource/en/application_note/an5096-getting-started-with-stm32g0-mcus-hardware-development-stmicroelectronics.pdf
- ST reference manual RM0444 Rev 6: https://www.st.com/resource/en/reference_manual/rm0444-stm32g0x1-advanced-armbased-32bit-mcus-stmicroelectronics.pdf
- ST errata ES0548 Rev 4: https://www.st.com/resource/en/errata_sheet/es0548-stm32g0b1xbxcxe-device-errata-stmicroelectronics.pdf
- JLCPCB exact MCU listing: https://jlcpcb.com/partdetail/STMicroelectronics-STM32G0B1CBT6/C2847904

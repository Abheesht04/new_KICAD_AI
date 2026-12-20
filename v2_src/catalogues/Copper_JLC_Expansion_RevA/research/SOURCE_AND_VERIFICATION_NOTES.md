# Source and verification notes — 2026-12-16

## What the sources establish

JLCPCB's public Parts Library currently exposes categories including embedded processors/controllers, sensors, IoT/communication modules, resistors, connectors, power management, capacitors, transistors, data acquisition, motor drivers, optoelectronics and RF/wireless. JLC describes its Smart BOM as matching against a multi-million-part component database. Public pages distinguish Basic/Extended listings and Economic/Standard PCBA eligibility. These are distinct fields and should not be conflated.

## Exact component identities captured

| LCSC | MPN | Manufacturer | JLC package | Scope |
|---|---|---|---|---|
| C2847904 | STM32G0B1CBT6 | STMicroelectronics | LQFP-48(7x7) | STM32 target |
| C2934560 | ESP32-C3-WROOM-02-N4 | Espressif Systems | SMD 20x18 mm | ESP32 module |
| C2040 | RP2040 | Raspberry Pi | LQFN-56(7x7) | RP2040 MCU |
| C14877 | ATMEGA328P-AU | Microchip Technology | TQFP-32(7x7) | Arduino-class AVR |
| C780769 | AP63203WU-7 | Diodes Incorporated | TSOT-23-6 | 3.3 V buck candidate |
| C55266 | TPS2553DBVR | Texas Instruments | SOT-23-6 | USB power switch |
| C7519 | USBLC6-2SC6 | STMicroelectronics | SOT-23-6L | USB ESD protection |
| C165948 | TYPE-C-31-M-12 | Korean Hroparts Elec | SMD, 16P | USB-C receptacle; drawing/footprint review required |
| C82344 | W25Q32JVSSIQ | Winbond Electronics | SOIC-8-208mil | SPI NOR flash |
| C12084 | SN65HVD230DR | Texas Instruments | SOIC-8 | CAN transceiver |
| C6186 | AMS1117-3.3 | Advanced Monolithic Systems | SOT-223 | Legacy LDO option; not recommended by default without thermal/dropout review |
| C82942 | ME6211C33M5G-N | MICRONE | SOT-23-5 | 3.3 V LDO candidate |
| C1550553 | CP2102N-A02-GQFN28 | Silicon Labs | QFN-28-EP(5x5) | USB-UART bridge; listed out of stock in retrieved snapshot, no stock persisted |
| C7464026 | CH340C | WCH | SOP-16 | USB-UART bridge |
| C4182392 | CRCW06031K00FKECC | Vishay Intertechnology | 0603 | Existing 1 kΩ record |
| C471806 | RC0603DR-071K5L | YAGEO | 0603 | Existing 1.5 kΩ record |

All listed records are JLC Extended listings in the retrieved page evidence. The `jlc_parts.sx` file stores no stock, price, or observed_date. Availability must be checked live at order/quote time.

## Direct JLCPCB source pages

- STM32G0B1CBT6 C2847904: https://jlcpcb.com/partdetail/STMicroelectronics-STM32G0B1CBT6/C2847904
- ESP32-C3-WROOM-02-N4 C2934560: https://jlcpcb.com/partdetail/ESP32-C3-WROOM-02-N4/C2934560
- RP2040 C2040: https://jlcpcb.com/partdetail/RaspberryPi-RP2040_RP2B2/C2040
- ATMEGA328P-AU C14877: https://jlcpcb.com/partdetail/15549-Microchip_Tech_ATMEGA328PAU/C14877
- AP63203WU-7 C780769: https://jlcpcb.com/partdetail/C780769
- TPS2553DBVR C55266: https://jlcpcb.com/partdetail/TexasInstruments-TPS2553DBVR/C55266
- USBLC6-2SC6 C7519: https://jlcpcb.com/partdetail/C7519
- TYPE-C-31-M-12 C165948: https://jlcpcb.com/partdetail/C165948
- W25Q32JVSSIQ C82344: https://jlcpcb.com/partdetail/WinbondElec-W25Q32JVSSIQ/C82344
- SN65HVD230DR C12084: https://jlcpcb.com/partdetail/SN65HVD230DR/C12084
- AMS1117-3.3 C6186: https://jlcpcb.com/partdetail/AMS1117-3.3/C6186
- ME6211C33M5G-N C82942: https://jlcpcb.com/partdetail/C82942
- CP2102N-A02-GQFN28 C1550553: https://jlcpcb.com/partdetail/SiliconLabs-CP2102N_A02GQFN28/C1550553
- CH340C C7464026: https://jlcpcb.com/partdetail/WCH_Jiangsu_Qin_Heng-CH340C/C7464026
- Vishay 1 kΩ C4182392: https://jlcpcb.com/partdetail/VishayIntertech-CRCW06031K00FKECC/C4182392
- YAGEO 1.5 kΩ C471806: https://jlcpcb.com/partdetail/YAGEO-RC0603DR071K5L/C471806

## Explicitly not claimed

- The JLC identity is not a substitute for the manufacturer's datasheet.
- JLC's listed package string is not proof that a chosen KiCad footprint is geometrically correct.
- The presence of an LCSC ID does not prove Basic status, current stock, assembly class, correct CPL rotation or that the item is available for every PCBA service.
- The added IC sourcing records are not yet complete engineering PartRecords: pin maps, electrical pin types, ratings and models still need individual engineering review.
- The USB-C connector TYPE-C-31-M-12 must have its manufacturer drawing compared against the actual KiCad footprint; the existing source notes already flag a possible mismatch with a commonly used HRO footprint.

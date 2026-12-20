# LibrePLC32 rev 2: PCBWay order package

Generated on 2026-12-20 from `plc/kicad/` (branch `copperpilot-trial`). The gerbers, drill files,
IPC netlist and positions come from the PCBWay Fabrication Toolkit export code, run without the
KiCad GUI. The BOM is generated from the schematic netlist.

## Files

| File | Upload to PCBWay as |
|------|---------------------|
| `LibrePLC32_rev2_gerber.zip` | Gerber files: 4 copper layers, mask, paste, silk, outline, PTH and NPTH drills |
| `LibrePLC32_rev2_BOM.csv` | BOM (92 lines, 261 placed parts, plus 3 fuses inserted by hand) |
| `LibrePLC32_rev2_positions.csv` | Centroid / pick-and-place file (top side only; origin is the bottom-left board corner) |
| `LibrePLC32_rev2_netlist.ipc` | IPC-D-356 netlist for their electrical test (optional) |

## PCB order settings

- **Layers:** 4. Stackup: 35 µm (1 oz) copper on every layer, 0.1 mm prepreg, 1.24 mm core, 1.6 mm total.
- **Size:** 154.5 × 112.9 mm.
- **Material:** FR-4, TG150 or higher.
- **Min track / spacing:** pick **5/5 mil** (or 4/4 mil). The layout has spots down to 0.131 mm (5.2 mil)
  spacing, carried over from rev 1. Min track 0.18 mm.
- **Min hole:** 0.3 mm (vias 0.6/0.3 mm, 669 of them). Vias are tented or plugged, as you prefer.
- **Surface finish:** ENIG is recommended, because of the ESP32 LGA module, the QFNs and the W5500.
  HASL lead-free also works.
- Solder mask and silkscreen colour: your choice.

## Assembly order settings

- **Sides:** top side only. 238 SMD and 23 through-hole parts. Through-hole parts: screw terminals,
  RJ45, relays, USB-C shells, slide switches, pin headers.
- **Fiducials:** FID1, FID2, FID3, 1 mm.
- **Not assembled:**
  - R120 is DNP on purpose.
  - Test points TP* and mounting holes H1–H8 are bare pads.
- **Fuses:** FH1, FH2 and FH3 are holders. Their Nano2 fuses (BOM lines FH1-FUSE, FH2/FH3-FUSE) are
  pushed in by hand after reflow. Without them, PWR_CAN and USB power are open.
- Confirm these before ordering:
  - LED colour (BOM says green).
  - The Littelfuse fuse part numbers.
  - The ROHM ESR03 part number for R24–R31. Any 0.25 W 0603 resistor works there.
  - The ESP32-S3-MINI-1U needs an external U.FL 2.4 GHz antenna, not included.

## What changed from rev 1 (the assembled prototype)

**Connections** (schematic, PCB and netlist all checked):
1. ESP32 EN (U10 pad 45) is now connected to the reset network (R45/C11/SW1/Q3). Before, it floated.
2. UART between the ESP32 and the CP2102N is crossed over correctly (TX→RXD, RX→TXD). Auto-program over
   USB2 now works.
3. Preload resistors R124 and R125 (330 Ω 1206) are added across the isolated 5 V rails. They keep the
   unregulated B0505 outputs below the transceivers' 5.5 V limit.

**Values:**
4. W5500 EXRES1 is now 12.4 kΩ 1%: R119 = 12.4k, and R120 is not fitted (it was 6.2k ∥ 6.2k = 3.1k).
5. Ethernet terminations are now 49.9 Ω 1% (R108–R111 were "49").
6. LDO soft-start C38 10 µF → 100 nF, so +3V3 rises in about 12 ms instead of about 1.2 s. Reset RC
   C11 100n → 1 µF. Boot RC C14 100n → 10 nF.
7. eFuse current limit R93 1k → 4.7k, giving 6.7 kΩ total and about 5.2 A. The Tokmas TPS26630 clone
   needs 5–100 kΩ.
8. Buck compensation R78 10k → 1k and C31 4.7n → 10n. This matches the real (DC-bias derated)
   capacitance of the 0603 47 µF output caps.
9. R115 no longer carries the zener's LCSC number. It is a 3 kΩ 1 W 2512 resistor.
10. The BOM specifies 0.25 W 0603 for the digital-input resistors R24–R31. 0.1 W parts overheat at 24–36 V.

**Fabrication fixes:**
11. Connector and switch pegs (RJ45, USB-C, microSD, slide switches) are now non-plated holes. They were
    plated with no copper ring.
12. The RJ45 shield pads have a proper annular ring. It was 0.013 mm.
13. U16, U22, U23 and F2 are marked SMD, so they are in the position file. Mounting holes and test
    points are excluded.
14. Three fiducials and a "REV 2 2026-12" silkscreen mark are added.

**Checks:** DRC: 0 errors, 0 unconnected, 0 schematic-parity issues. The remaining warnings were already in
rev 1: silkscreen overlaps, 10 single-spoke thermals, 8 V_FIELD/V_IN_MAIN stitching vias, 1 copper sliver.
There are also "footprint differs from library" notes for the footprints fixed in items 11–13. The ERC
results match rev 1 apart from the fixed EN error.

## Not changed (known limitations, for a later revision)

- **No ESD protection on the USB data lines.**
- **USB-only power back-feeds V_FIELD** through the buck's body diode (about 3.9 V). It's harmless
  apart from the inrush into the 440 µF bulk caps. Power the board from 24 V when testing field I/O.
- **Small buck input caps:** they are 2.2 µF 0603 50 V. 100 V 1210 parts would be better but don't fit
  the current layout.
- **Earth/shield cap C64:** it is a 1 nF 0603 100 V part, not a 2 kV safety cap.
- **Isolation is functional only:** the bus connectors carry system GND and PWR_CAN, and the inner
  planes run under the isolators. The CAN and RS-485 ports are not isolated to a safety standard.
- **Relays:** rate them for **30 V AC/DC, 3 A max**. The contact-to-logic spacing is not suitable for
  mains voltage.

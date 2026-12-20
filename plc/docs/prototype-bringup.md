# LibrePLC32 prototype: bring-up and rework guide

This guide is for the board you already assembled. It matches the current schematic and PCB: the
electrical design has not changed since it was routed. The fixes below are bodges. v2 will fix them
properly.

**Finding parts.** Positions are in mm from the board's **top-left corner, seen from the component
side** (x to the right, y down; the board is 154.5 × 112.9 mm). The quickest way to find a part is
`plc/kicad/bom/ibom.html`: open it in a browser and type the reference into the filter box.

**Parts.** Every replacement value below is in your April BOM (`plc/kicad/LibrePLC32.csv`): 12.4k,
4.7k, 15k, 470 Ω, 1µ, 100n, 10n.

**Firmware.** `firmware/bringup/` holds a test firmware that checks every chip from the USB console.

---

## 0. Before applying power

1. **Write down your existing jumper wires.** Note where each one goes and why. Some of them may
   already do one of the fixes below.
2. **Check the fuse holders.** FH1, FH2 and FH3 are holders only; the BOM has no fuses for them.
   - FH1 (68.2, 98.1) feeds PWR_CAN, the power pin of both bus connectors.
   - FH2 (41.0, 40.2) feeds USB1 VBUS.
   - FH3 (37.1, 16.3) feeds USB2 VBUS.
   - **Leave FH2 and FH3 empty for bring-up.** The USB data lines still work, and nothing can
     back-feed the 24 V rail from USB (see step 9).
3. **Resistance checks** (meter on Ω, black probe on a GND test point). Anything under about 10 Ω is a
   short: find it before you power up.

   | Rail     | Test point               | GND point            |
   |----------|--------------------------|----------------------|
   | V_IN_MAIN | TP32 (106.1, 66.8)      | TP31 (114.9, 66.6)   |
   | V_FIELD  | TP28 (91.7, 99.5)        | TP27 (58.5, 98.7)    |
   | +5V      | TP21 (86.3, 36.8)        | TP22 (80.9, 37.9)    |
   | +3V3     | TP23 (107.6, 52.6)       | TP24 (112.7, 49.6)   |

## 1. First power-up (bench supply, 24 V, 200 mA limit)

Feed 24 V into the main input. Expect a short current-limited inrush, then about 50–120 mA idle.
**If the supply stays in current limit for more than 1 s, switch off.**

| Measure                | Where                                                      | Expect |
|------------------------|------------------------------------------------------------|--------|
| V_IN_MAIN              | TP32                                                       | 24 V |
| +3V3_AUX (eFuse ~SHDN) | TP33 (103.4, 60.1)                                         | 3.0–3.4 V. A reading of 0 V or ~24 V means R115 (99.0, 64.6) is the wrong part: the BOM gave R115 the zener's LCSC number. It must be a 3 kΩ 2512. |
| V_FIELD                | TP28                                                       | 24 V. If it reads 0 V, check that SW3 (76.8, 70.1) isn't held down: it is the output-disable button. |
| +5V                    | TP21                                                       | 4.95–5.05 V |
| +3V3                   | TP23                                                       | 3.30–3.35 V |
| ISO_CAN supply         | across C61 (135.3, 51.5), **not** to GND                   | 4.8–5.5 V |
| ISO_RS485 supply       | across C62 (133.7, 28.1), **not** to GND                   | 4.8–5.5 V |
| Coin cell              | U11 holder (99.3, 15.3)                                    | about 3 V |

Write down the idle current. Once all of these are right, raise the limit to 1 A.

## 2. Slow 3.3 V start-up (C38, C11, C14)

C38 sets the LDO soft-start. At 10 µF, +3V3 takes about **1.2 s** to rise. The ESP32 and W5500
come out of reset while their supply is still climbing, which can cause brown-out resets and
boot-mode glitches.

- Put a scope on TP23 at power-up: you should see the slow ramp.
- **C38 (109.5, 35.7): 10µ → 100n.** The ramp drops to about 12 ms.
- **C11 (75.4, 20.7): 100n → 1µ.** This is the reset RC (10k × 1µ = 10 ms). It only works once
  step 3 is done.
- C14 (67.1, 26.1, on BOOT/IO0) can stay. Change it to 10n only if you see the board start in
  download mode by itself.

## 3. ESP32 EN pin is not connected (needs the module lifted)

Pad 45 (EN / CHIP_PU) of U10 has no trace at all. The reset network (R45, C11, SW1, Q3) never
reaches the ESP32. EN has no internal pull-up, so the chip may not start, may start only sometimes,
or may reset at random.

**Try the rest first.** If USB1 enumerates (step 4), the chip happens to be starting, and you can do
this rework after the other tests pass. If USB1 never shows up, do it now.

How to do it:
1. Pad 45 is at (47.1, 64.6), under the right edge of the module. It is the second pad down from the
   top-right corner. The GND pad 46 sits in the corner itself.
2. Hot-air the module off: preheat from below and use about 350 °C on top. Lift it straight up.
3. Tin pad 45 on the PCB. Solder a 0.1 mm enamelled (magnet) wire to it and lay the wire flat,
   running out to the **right** (+x). It only has to pass about 0.7 mm under the module edge.
4. Reflow the module back on. Check with a meter that the wire is **not** shorted to pad 44 (IO46,
   goes to TP16) or pad 46 (GND).
5. Take the wire to the **R45/C11 node**. That is the C11 pad that is not GND, at about
   (76.2, 20.7). Route it up along x ≈ 50 and then right along y ≈ 20, keeping clear of the buck
   (x 73–97, y 36–58). Fix it down with Kapton tape.
6. Check: EN should read 3.3 V, and pressing SW1 (80.4, 19.0) should reset the board.

## 4. Programming: use USB1, not the CP2102N

On the CP2102N port (USB2), TXD0 is wired to the CP2102N's TXD and RXD0 to its RXD: TX meets TX.
USB2 cannot program or log until that is fixed. **Use USB1 (32.2, 43.2) instead.** It is the
ESP32-S3's built-in USB-Serial/JTAG, and it needs no EN pin.

- First flash: hold **BOOT (SW2, 67.8, 19.1)** while switching the 24 V on, then release it. The
  chip starts in download mode.
- `cd firmware/bringup && pio run -t upload && pio device monitor`
- After that, uploads reset the chip automatically over USB1.

**Optional: fix USB2 as well.** Both UART traces run in parallel on the **bottom layer**: UART_TX at
x = 52.9 and UART_RX at x = 54.2, from y ≈ 24 to y ≈ 51. Seen from the bottom, x is mirrored, so
they sit at 101.7 mm and 100.4 mm from that side's left edge.
1. Cut both traces at y ≈ 38.
2. Scrape the solder mask on each trace about 3 mm above and 3 mm below the cuts.
3. Solder two thin insulated wires in an X:
   - upper TX (CP2102N side) → lower RX (ESP side)
   - upper RX → lower TX
4. Auto-reset over USB2 also needs step 3.

## 5. Ethernet: EXRES1 is 3.1 kΩ instead of 12.4 kΩ

R119 and R120 (6.2k each) are in parallel on EXRES1, which gives 3.1 kΩ. The W5500 needs
12.4 kΩ 1%. With the wrong value the transmit level is wrong: the link may not come up, may drop,
or may only run at 10 Mbit.

- **Remove R120 (5.1, 39.1).**
- **Replace R119 (5.1, 40.6) with 12.4k 1%.** Your BOM had one, at R84.
- Test: the self-test prints `[ETH] link up 100 Mbit full duplex` and `got IP`. Ping that address
  from your PC.

## 6. Isolated 5 V rails (B0505)

The B0505XT modules are unregulated. With almost no load, their output can rise above the 5.5 V
that the ISO1042 and ISO1500 are rated for.

- Measure across C61 and C62 with nothing plugged into the bus connectors (step 1).
- **If either reads above 5.5 V**, add a load: two 470 Ω 0603 resistors stacked in parallel across
  that capacitor. That gives about 235 Ω, about 21 mA and about 53 mW per resistor.

## 7. Bus ground (only if other devices share your GND)

The bus connectors carry PWR_CAN and **system GND** on pins 1 and 2, while the transceivers'
ground (ISO−) floats. If you power the other devices from PWR_CAN, they share your GND anyway, so
tie the two grounds together:
- ISO_CAN−: the C61 pad that beeps to U14 pin 5 → TP29 (127.8, 49.3)
- ISO_RS485−: the C62 pad that beeps to U18 pin 9 → TP25 (111.8, 22.4), or CN12 pin 2

## 8. eFuse current limit (Tokmas TPS26630 clone)

ILIM is set by R93 + R76 + R75 = 3 × 1k = 3 kΩ. The clone only supports 5–100 kΩ, so 3 kΩ means
the current limit is undefined: roughly 11 A or none at all.

- **R93 (76.0, 81.6): 1k → 4.7k.** That makes 6.7 kΩ, about 5.2 A.
  - Alternatively, R93 → 6.2k (for example the R120 you removed) and bridge R75 and R76. That makes
    6.2 kΩ, about 5.5 A.
- **Optional, 24 V-only board: R72 (76.0, 87.3): 56k → 15k.** The cutoffs move from
  under 7.7 V / over 36.3 V to **under 16.5 V / over 33 V**. Leave R72 as it is if you might
  power the board from 12 V.
- R121 can stay. The PGOOD threshold is wrong (25.2 V), but PGOOD doesn't drive anything on this
  board.

## 9. USB-only power back-feeds V_FIELD

If FH2 has a fuse (or a bridge) and only USB is plugged in, current flows +5V → L2 → the buck's
high-side body diode → V_FIELD, at about 3.9 V. That charges the 440 µF bulk caps with no inrush
limit and runs the output switches below their minimum voltage.
- **Keep FH2 and FH3 empty**, and always have 24 V on when testing.

## 10. Run the test firmware

On boot it prints a self-test over USB1. Every test reports PASS or FAIL with a hint.

- **I2C:** expects 0x20 TCA9535, 0x38 AHT20, 0x48 ADS1115, 0x52 RV-3028.
- **TCA9535:** clears the output latches **before** making the pins outputs. The chip powers up
  with all outputs high, which would switch every output and relay on.
- **ADS1115:** uses the ±4.096 V range. The ±2.048 V range clips output current at about 3.96 A.
  It reads total current from the eFuse IMON pin (86.5 mV/A) and per-output current (0.517 V/A).
- **RV-3028:** coin-cell switchover is **off** from the factory. Run `rtc bsm` once: it enables
  switchover and turns trickle charging off, saved in the RTC's EEPROM. Then set the clock with
  `rtc set 2026-12-20 14:30:00`.
- **Pull-ups:** ADC_RDY (IO12) and SD card-detect (IO9) have none on the board, so the firmware
  turns on the internal ones.
- **CAN:** sends a frame in self-reception mode through the ISO1042. Turn SW4 (termination) **on**
  first.
- **RS-485:** `rs485 hello` sends a line at 115200 8N1. Anything received is printed. You need a
  USB-RS485 adapter on CN12 (pin 3 = B, pin 4 = A).
- **Digital inputs:** connect COM to 0 V and put 24 V on DI1. You'll see `[DI] change`. Then try
  COM = +24 V and DI = 0 V: the optos work both ways.
  - **Keep inputs at 24 V or less.** R24–R27 are 0603 parts and dissipate 93 mW at 24 V, which is
    almost their 100 mW rating.
- **Outputs:** `out 1 1` with a resistive load, such as 1 kΩ 1 W or a 24 V lamp. Then run `power`.
  - No large inductive loads: the board has no output TVS.
- **Relays:** `relay 1 1`. They are low-voltage only, 30 V AC/DC 3 A max.
- **`watch`** prints the inputs, faults and total current every 0.5 s.

## 11. Buck converter check

Scope TP21 against TP22, with a short ground spring and the 20 MHz bandwidth limit on.
- **Ripple:** below about 50 mV peak-to-peak.
- **Load step:** run `relay 1 1` and `relay 2 1` (the coils draw about 70–90 mA each), then switch them
  off. The +5V should settle in under about 100 µs with no ringing.
- **If it rings:** the 47 µF 0603 output caps (C33, C35, C36) lose most of their capacitance at
  5 V. As a bodge, stack an extra 47 µF on C35.

## 12. Bodge log

Write down every change, using this template:

```
date | ref | was | now | why | result
```

Send me the log and the self-test output. v2 gets checked against both.

## What the symptoms usually mean

- **USB1 never appears** → EN floating (step 3), or +3V3 missing.
- **Random resets, or "reset reason: BROWN-OUT"** → C38 not fixed (step 2), or the 24 V supply is
  current-limiting.
- **I2C scan finds nothing** → +3V3, the pull-ups R65/R66, or a solder bridge on U1/U4/U9.
- **W5500 FAIL** → 3V3A (ferrite L3), the X1 25 MHz oscillator, or ETH_RST.
- **Ethernet link drops, or 10 Mbit only** → step 5.
- **CAN FAIL** → isolated rail (C61), SW4, or R91/R92 (0 Ω).
- **+5V missing** → check V_FIELD first, because the buck is fed from it through F2. If V_FIELD is
  missing too, check the eFuse (U16), SW3 and TP33.

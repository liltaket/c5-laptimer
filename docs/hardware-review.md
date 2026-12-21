# Hardware review: fixes for the current board and the next revision

The board design was read from timmyfpv/C5Timer at commit 13a0d17
(`Timer.kicad_pcb` and its schematic sheets): component values, pad nets,
tracks, vias and zones. Coordinates are KiCad board coordinates in mm, as
pcbnew shows them; most parts named here sit on the bottom side (B.Cu).

Each claim is marked:

- **verified**: read from the KiCad files, a data sheet, or the firmware
  source;
- **measured**: seen on a running board;
- **assumption**: estimated, or not yet checked.

Battery runtimes assume 2× 18350 in parallel at about 2000 mAh in total
(assumption: the cells are not identified). At that size, 1 mA costs about
1.2 % of the battery per day.

## Summary

| # | Item | Gain | Current board | Next revision |
|---|---|---|---|---|
| 1 | 5 V boost lands on PMID, the LEDs sit on VBUS | LEDs and buzzer on battery | Turn the boost off on battery (firmware). A bodge exists only as an experiment | LEDs on PMID behind a load switch |
| 2 | W5500 draws 13 mA in power down | 13 mA, the largest sleep current | Firmware experiment: hold it in reset. No safe bodge | Load switch with isolated SPI lines |
| 3 | No NTC at the cells | Charging safety | NTC bodge (needs a decision) | NTC on the battery |
| 4 | Red 3.3 V power LED (LED2, R50) | 1.3 to 1.5 mA, always | Remove R50 | Jumper or GPIO-driven |
| 5 | Charger ADC keeps REGN and the TS divider on | About 0.15 mA plus ADC bias | Firmware: one-shot ADC on battery | Same |
| 6 | LED data at 3.3 V into 5 V WS2812B, no decoupling | Flicker-free LEDs | Only if flicker persists | Level shifter, 100 nF per LED |
| 7 | All seven LP GPIOs are taken; LoRa cannot wake deep sleep | Deep-sleep wake from LoRa | One cut and one wire (loses GPS PPS) | New pin plan, I2C expander |
| 8 | SX1281 runs on its LDO | RX 12 mA → 6 mA | Advanced bodge: one inductor | Fit the 15 µH inductor |
| 9 | No power button (QON unconnected) | Turn on from ship mode without PoE | Advanced bodge | Button or reed switch on QON |
| 10 | No discharge current measurement | Makes every saving measurable | INA219 module in the battery lead | Fuel gauge or shunt monitor |
| 11 | Charger INT and STAT not connected | Event-driven power handling | Not worth a bodge | INT to an LP GPIO |
| 12 | GPS backup, reset and EXTINT unconnected | Hot starts after power off; recovery | None | V_BCKP, RESET_N to the expander |
| 13 | PoE is not isolated from the board ground | Safety with USB | Keep the rule: never USB with PoE | Isolated PoE, or document it |
| 14 | Test and measurement points | Faster bring-up | None | See the list |

Safe to do now, all reversible: remove R50 (item 4), and the firmware changes
in items 1 and 5. Everything else needs a decision or a measurement first.

## 1. The 5 V boost lands on PMID, not on the LED rail

**Problem.** On battery the WS2812B LEDs and the buzzer get no power. The
charger reports VBUS_STAT 7 (OTG), OTG_CONFIG 1 and no fault, but the VBUS
ADC reads its floor of 2600 mV (measured).

**Cause (verified).** The BQ25895 boosts onto its **PMID** pin (pin 23), not
onto VBUS (pin 1):

- BQ25895 data sheet (SLUSC88C), pin table: PMID is the "battery boost mode
  output". Section 8.2.5 says boost power is delivered "through PMID pin",
  and the OTG pin description says boost runs only when "no input source is
  detected at VBUS".
- TI's support forum ("BQ25895: Turn off Q1 RBFET") says the reverse blocking
  FET between VBUS and PMID is turned off in OTG mode, to isolate VBUS and
  detect an adapter being plugged in.
- Data sheet table 8-6: the VBUS ADC does convert in boost mode, so the
  2600 mV floor (code 0) means VBUS really sits at 0 V.

On this board, PMID (net `/BATTERY/PMID`) has only C86 and C87 (2× 22 µF) on
it (verified). The `/5V` net carries U12 VBUS, C82 (1 µF), D3 (PoE buck
output), D4 (USB-C VBUS), R31 (the buck's feedback divider), R51 (buzzer) and
the VDD of all 17 WS2812B (verified). The boost therefore runs into 44 µF and
nothing else, and the LEDs never see it.

**Confirm with a meter (optional, low risk).** On battery, measure C86 or
C87 to ground: expect about 5.1 V. C82 should read about 0 V.

**Current board.**

- Firmware, now: on battery, clear OTG_CONFIG (REG03 bit 5). The boost has
  nothing to feed, so this costs nothing. It saves the boost's no-load
  current, which the data sheet does not give (assumption: on the order of
  1 mA). Set it again when power returns, and after any charger register
  reset.
- Don't bridge PMID to `/5V` with a wire or a diode. As soon as VBUS sees
  voltage, the charger treats it as an adapter and leaves OTG, so the rail
  would just switch on and off. A plain wire would also bypass the reverse
  blocking FET, which carries the charger's input current sensing, while on
  PoE.
- Experiment, if LEDs on battery are worth it before the next revision:
  - Fit a Schottky diode (for example a BAT54 or a DSK34) with its anode on
    the PMID pad of C86 and its cathode on the `/5V` pad of C82. The two
    pads are about 2 mm apart, at (77.14, 75.72) and (78.27, 76.91).
  - On battery the firmware sets EN_HIZ (REG00 bit 7) before it enables
    OTG, and clears EN_HIZ as soon as the PoE sense (GPIO1) sees power.
  - It is unknown whether the BQ25895 keeps boosting with HIZ set and VBUS
    at about 4.8 V. Try it with a meter on C82, LEDs at low brightness.
  - Electrical risk is low. On PoE the diode is reverse biased, because
    PMID sits a few mV below VBUS. The worst case on battery is the boost
    turning on and off.
  - The firmware risk is a crash on PoE with HIZ still set: the battery then
    stops charging until reboot. To undo, remove the diode.
- The other way is to move all LEDs from `/5V` to PMID. That needs four or
  more cuts, one of them through the `/5V` copper pour at D3. D4 and the LEDs
  share via (81.97, 87.32), and the right-hand LEDs are fed on an inner
  layer. Not recommended.

**Next revision.** Feed the LED rail (and the buzzer) from PMID through a
load switch (for example a TPS22918), enabled from the ESP:

- On battery the boost drives PMID.
- On PoE and USB, PMID follows VBUS through the charger's input FET.
- The LED current then counts against the charger's input limit (item 13
  covers ILIM).
- With the switch off, the LEDs draw nothing. The data sheet gives 2 mW
  static power per XL-4020RGBC, about 0.4 mA each at 5 V, so about 7 mA for
  the chain.

Keep a cap of at least 40 µF on PMID, as the data sheet requires for OTG up
to 2.4 A.

**Gain.** LEDs (charge gauge, warnings) and the buzzer work on battery. With
the switch, the dark LED chain stops costing about 7 mA whenever 5 V is up.

## 2. The W5500 draws 13 mA in power down

**Problem.** On battery the firmware powers the W5500 PHY down after 60 s,
but the chip still draws current (verified in the data sheet).

**Evidence (verified).**

- W5500 data sheet, section 5.4: power down 13 mA, unlinked
  (auto-negotiation) 65 mA, 100M link 128 mA.
- The digital supply, VDD (pin 28), is on `/3v3` directly. The analog
  AVDD pins are on `/ETHERNET/3V3A`, fed from `/3v3` through ferrite FB1.
- RSTn (GPIO9, pull-up R27), INTn (GPIO8) and SCSn (GPIO10, pull-up R26) all
  go to the ESP.
- SPI SCK, MOSI and MISO are shared with the SX1281.
- No load switch.

Holding RSTn low is not specified in the data sheet (assumption: the 25 MHz
oscillator and the internal 1.2 V regulator keep running, so it saves little).

**Current board.**

- Firmware experiment: on battery with no link, hold RSTn low instead of
  powering down the PHY. Measure the battery current both ways (item 10). It
  costs nothing to try. The driver re-initialises the chip on release.
- Don't remove FB1 alone. It cuts only AVDD, Ethernet stops working, and
  VDD stays powered.
- A load switch bodge is not recommended:
  - It needs a cut on the VDD trace, a P-MOSFET and a control pin. GPIO8
    could be the control pin if the INT trace is cut and the driver polls.
  - The real problem is the shared SPI bus. An unpowered W5500 clamps MISO
    through its ESD diodes whenever the SX1281 drives it high, and gets
    back-powered through the CS and RST pull-ups (R26, R27 to `/3v3`). LoRa
    could break.

**Next revision.**

- A load switch (for example a TPS22917) for both VDD and the FB1 input,
  enabled from the ESP or an I2C expander.
- Put the W5500's MISO behind a buffer with power-off protection (for
  example a 74LVC1G125 powered from the switched rail), so it cannot load
  the shared bus.
- Move R26 and R27 to the switched rail.
- Hold CS and RST low in firmware while the chip is off.

**Gain.** About 13 mA in every sleep state, from roughly 6 days on a full
battery to months (see the sleep budget below).

## 3. No temperature sensing at the cells

**Problem.** The charger's TS pin sees a fixed divider, so it cannot stop
charging when the cells are too cold or too hot. The firmware works around
this with the chip temperature (stop below 25 °C, resume above 28 °C), but
the chip runs 25 to 30 °C above the room (measured), so it says little about
the cells.

**Evidence (verified).**

- R55 is 10 kΩ from REGN to TS, and R56 is 15 kΩ from TS to ground: 60 % of
  REGN, matching the measured 60.1 %.
- There is no thermistor footprint. Charging is at up to 1 A.

**Current board (needs a decision: this changes when charging is allowed).**

- Change R55 (0402, F.Cu at 73.81, 76.01) to 5.23 kΩ and R56 (0402, B.Cu at
  73.79, 81.66) to 30.1 kΩ.
- Fit a 103AT NTC (10 kΩ, B 3435) from TS to ground, in parallel with R56,
  with its body taped against the cells.
- These are the data sheet values for a 0 to 45 °C window (section 8.2.7.5,
  equation 2: RT1 = 5.21 kΩ, RT2 = 29.87 kΩ).
- At 25 °C, TS sits at 59 %.
- Never change only the resistors: without the NTC, TS reads 85 %, which is
  the cold limit, and charging stops.
- To undo, refit 10 kΩ and 15 kΩ.
- Firmware: none needed. It can drop the chip-temperature guard, or keep it
  as a second line.

**Next revision.** NTC on the battery (a two-wire lead or a pad next to the
cells) with the divider above.

**Gain.** Real JEITA-style protection at the cells instead of a proxy.

## 4. The red 3.3 V power LED

**Problem.** LED2 is always on whenever 3.3 V is up, including in deep
sleep.

**Evidence (verified).**

- R50 (1 kΩ, 0402, B.Cu at 95.00, 68.07) runs from `/3v3` to LED2's anode.
- LED2 (red 0402, B.Cu at 96.52, 67.62) has its cathode to ground.
- (3.3 V − about 1.9 V) / 1 kΩ ≈ 1.3 to 1.5 mA (assumption: forward voltage
  at this current).

**Current board.**

- Remove R50.
- No risk: nothing else uses that net.
- To undo, refit a 1 kΩ 0402.
- Firmware: none.

**Next revision.** A solder jumper in series, or drive the LED from a GPIO
or expander pin.

**Gain.** 1.3 to 1.5 mA, about 35 mAh a day. It is the largest sleep current
once the W5500 is fixed.

## 5. The charger's continuous ADC on battery

**Problem.** The firmware runs the BQ25895 ADC continuously (CONV_RATE = 1;
verified in `power.cpp`, `startAdc()`).

**Evidence (verified).** Data sheet 8.2.8: while the battery monitor runs,
REGN is on. REGN biases the TS divider, R55 + R56 = 25 kΩ, which draws about
0.15 mA from REGN. The ADC's own bias current is not given.

**Current board.** Firmware: on battery, use one-shot conversions
(CONV_START) at the power poll rate, or only before each reading. The comment
in `power.cpp` says one-shot never finished with no battery fitted; on
battery a battery is always present. Keep continuous mode on PoE.

**Next revision.** Same. If the NTC divider is fitted (item 3), it draws
about 0.3 mA while REGN is on, so this matters more.

**Gain.** About 0.15 mA (verified for the divider), plus the ADC bias
(assumption).

## 6. LED data level and LED decoupling

**Problem.** Random wrong-LED flicker has been seen.

**Evidence (verified).**

- GPIO3 drives LED1's DIN directly: no series resistor, no level shifter.
- The buck regulates `/5V` to 1.0 V × (1 + 100 k/24.3 k) = 5.12 V. Its
  feedback divider R31/R32 senses after D3, and the LMR38020 reference is
  1.0 V.
- The XL-4020RGBC-WS2812B needs VIH ≥ 0.7 × VDD = 3.58 V. The ESP drives at
  most 3.3 V, and its data sheet minimum VOH is 0.8 × VDD = 2.64 V.
- `/5V` has only C82 (1 µF), next to the charger. No LED has a decoupling
  capacitor.
- LED1, 3, 4 and 5 are XL-1010RGBC on the back. The firmware never lights
  LEDs 0 to 3, so they act as repeaters only.

The firmware's RMT refill change may already have cured the flicker
(assumption: not yet confirmed).

**Current board.** Only if flicker persists:

- Use LED1 (always dark) as a level-converting repeater:
  - Cut the short B.Cu stub that feeds LED1's VDD from the `/5V` trace. It
    runs from (42.86, 59.33) to the LED1 pad at (41.80, 59.33), about 1 mm,
    and feeds only LED1.
  - Bridge the cut with a small silicon diode (1N4148WS or similar), anode
    on the trace side.
  - LED1 then runs at about 4.4 V, so it accepts 3.1 V as high. It drives
    LED3 at 4.4 V, which is above LED3's 3.58 V threshold.
- Risk: the cut is close to a 1 × 1 mm LED. LED1 also runs below the
  4.5 V minimum the XL-4020 data sheet gives; the XL-1010's limit is not
  checked.
- To undo, remove the diode and bridge the cut.
- Lowering the whole rail (R32) does not help enough, because the LED supply
  range starts at 4.5 V.
- Firmware: none.

**Next revision.**

- A single-supply level shifter powered from the LED rail (for example an
  SN74LV1T125, which has power-off protection, so a switched-off LED rail
  is safe).
- A 33 to 100 Ω series resistor at the first DIN.
- 100 nF at each LED (the LED data sheet calls decoupling at each LED essential).
- 10 to 22 µF of bulk on the LED rail.

**Gain.** Reliable LED data, and fewer resets from rail dips during bright
frames.

## 7. Interrupts and wake sources

**What is wired (verified).**

| Signal | ESP pin | LP GPIO? | Notes |
|---|---|---|---|
| SX1281 DIO1 | GPIO25 | no | Wakes light sleep (in use), not deep sleep. DIO2 and DIO3 unconnected |
| W5500 INTn | GPIO8 | no | Used by the Ethernet driver |
| GPS TIMEPULSE | GPIO0 | yes | Optional for the firmware: fix and UTC work without it |
| PoE sense (VIN/21) | GPIO1 | yes | Also drives Q4, which holds the charger's OTG pin low on PoE |
| Charger INT | none | | U12 pin 7 unconnected |
| GPS EXTINT, RESET_N | none | | |

The ESP32-C5's LP GPIOs are GPIO0 to GPIO6, data sheet table 2-5, LP IO MUX (verified).
All seven are in use: PPS, PoE sense, MISO, LED data, TXEN, RXEN, SCK. Nothing
is free, and GPIO16 to 22 go to the in-package flash.

**What LoRa wake from deep sleep is worth.**

- It needs the SX1281 in receive while the ESP sleeps: about 12 mA on the
  LDO (item 8), plus the AT2401C's LNA with RXEN held high (LNA current
  not verified: the data sheet was not available).
- ESP light sleep is 0.25 mA and deep sleep 0.012 mA (ESP32-C5 data sheet,
  table 5-12). The 0.24 mA difference is small next to a receiver that is
  always on.
- So deep-sleep LoRa wake pays only together with duty-cycled receive. On
  this board, that can be done in firmware with timed light-sleep wakes:
  short receive windows, with the base station sending long preambles.

**Current board (if deep-sleep LoRa wake is wanted).**

- Cut the B.Cu PPS trace between U1 pin 9 (GPIO0) and its via at (87.60,
  52.87), on the straight segment at x = 90.29 between y = 55.6 and 58.7.
  The trace is 0.15 mm wide and about 1.2 mm from the ESP pads.
- Run a thin wire from the ESP side of the cut to the DIO1 via at (98.35,
  62.25), next to U1 pin 35, about 9 mm away.
- DIO1 then reaches GPIO25 and GPIO0; both are inputs.
- The GPS pulse is lost; the GPS keeps fix and UTC over UART.
- To undo, remove the wire and bridge the cut.
- Firmware: read DIO1 on GPIO0, add it as an LP wake source for deep sleep,
  and treat the PPS as absent.
- Keep RXEN (GPIO5) and TXEN (GPIO4) held through deep sleep. Both are LP
  pins. R41 and R43 (100 kΩ) pull TXEN and RXEN low at the AT2401C, so the
  PA stays off if the pins float.
- The DIO1 and LED-data traces are too short, or run on inner layers, to
  swap any other way.

**Next revision.**

- Put the wake sources on LP GPIOs: SX1281 DIO1, PoE sense, charger INT, a
  button, and RXEN if receive while asleep is wanted.
- Move SPI, LED data and TXEN to HP GPIOs; the GPIO matrix allows it.
- Add an I2C GPIO expander (for example a TCA6408) on the existing bus for
  slow outputs: the load switch enables, GPS RESET_N, the power LED.

**Gain.** A timer that sleeps at the ESP's microamp level and can still be
woken by the base station, instead of only by PoE.

## 8. SX1281 on its LDO

**Problem.** The SX1281 regulates with its internal LDO.

**Evidence (verified).**

- DCC_SW (U7 pin 14) is unconnected. VDD_IN and DCC_FB (pins 2 and 12)
  share a net with C60 and C61.
- SX1280/1 data sheet 14.7.1: with the LDO, "the penalty ... is a doubling
  of current consumption". RX at a 406 kHz bandwidth is 6.0 mA with the
  DC-DC (table 3-5), so about 12 mA on the LDO.
- The timer receives about half of the time while polled (measured: cycle
  of 226 ms).

**Current board (advanced, optional).**

- Fit a 15 µH inductor between DCC_SW (U7 pin 14, no trace) and the DCC_FB
  net, for example at the via at (65.06, 76.60) or on C61.
- Pin 14 is a bare QFN pad, so this means a fine wire to the pad edge, and
  the switching node then runs close to the RF path.
- Check receive sensitivity afterwards (packet loss at range).
- To undo, remove the inductor and keep the firmware on the LDO.
- Firmware: SetRegulatorMode(1) after each reset, only on boards with the
  inductor.

**Next revision.** Fit the 15 µH inductor as in Semtech's reference design.

**Gain.** About 6 mA while receiving: roughly 3 mA on average while polled,
and half of any receive-while-asleep budget (item 7).

## 9. No power button

**Problem.** Ship mode (about 12 µA) can only be left by plugging in PoE or
USB (verified: U12 QON, pin 12, unconnected; no button on the board).

**Evidence (verified).** Data sheet: QON low for tSHIPMODE (1.25 to 2.25 s)
turns the BATFET on and leaves ship mode. On battery, QON low for 12 to 18 s
power-cycles the system. QON has an internal pull-up.

**Current board (advanced).**

- Solder a wire to the edge of U12 pin 12 and connect a push button or a
  reed switch to ground.
- Risk: it is a 0.5 mm-pitch QFN pin between TS (pin 11) and BAT (pin 13).
  Check for a bridge with a meter before powering.
- To undo, remove the wire.
- Firmware: none needed. Optionally document the 15 s reset.

**Next revision.** A reed switch on QON, which can be worked with a magnet
through a closed case, or a recessed button. Bring it to an LP GPIO as well,
through a diode or as a separate contact, so the firmware can see presses.

**Gain.** Ship mode becomes a real "off", so the timer can be stored for
months and turned on in the field.

## 10. No discharge current measurement

**Problem.** The charger ADC measures charge current only (verified, table
8-6: IBAT not converted in battery-only mode). Every power saving is
therefore an estimate.

**Current board.**

- For a one-off reading, put a multimeter in series with the battery's
  positive lead. The cells solder to the BATT pad (79.56, 81.91) and the
  GND pad (78.65, 84.87).
- For a lasting reading, wire an INA219 module in the positive lead:
  - Power it from 3.3 V and connect SDA and SCL. R5 (F.Cu at 73.30, 82.00)
    has `/3v3` and SCL on its pads; R53 (F.Cu at 99.54, 58.60) has SDA and
    `/3v3`.
  - Address 0x40, so it does not clash with the charger at 0x6A.
  - A 0.1 Ω shunt drops 0.1 V at 1 A of charge current.
- Firmware: a small INA219 driver; read it in the power poll.
- To undo, remove the module.

**Next revision.** A fuel gauge (for example a MAX17048) or a shunt monitor
(for example an INA226) in the battery path. Add a 0 Ω link in the battery
path and one in 3.3 V, for a meter.

**Gain.** Measured currents for every sleep mode, and a real state of
charge.

## 11. Charger INT and STAT not connected

**Evidence (verified).** U12 INT (pin 7) and STAT (pin 4) are unconnected.
INT sends a 256 µs low pulse on every status change or fault. Plugging in
PoE is already seen on GPIO1, and USB is not.

**Current board.** Not worth a bodge: there is no free pin, and polling
every 2 s is fine while awake.

**Next revision.** INT through a 10 kΩ pull-up to an LP GPIO (item 7).

## 12. GPS

**Evidence (verified).**

- V_BCKP, RESET_N, EXTINT and SAFEBOOT_N are unconnected.
- The u-blox integration manual says to leave V_BCKP open when it is not
  used, so the current wiring is valid.
- Software standby works and draws about 0.05 mA (data sheet).
- In hardware backup (VCC and V_IO off, V_BCKP on) it draws 28 µA and keeps
  ephemeris and time for a fast restart.

**Current board.** None.

**Next revision.**

- Feed V_BCKP from an always-on low-Iq LDO (1.65 to 3.6 V) from the battery.
  It adds 28 µA, but gives hot starts after ship mode.
- Put RESET_N on the I2C expander, so a stuck receiver can be reset without
  a power cycle.
- A load switch on the GPS saves only about 0.05 mA over software standby.
  It is low priority.

## 13. Smaller findings

- **PoE isolation (verified).** The TPS2378 PD and the LMR38020 buck are
  non-isolated: the board ground is the PoE return. Anything earthed on the
  USB-C port (a computer) then ties into the PoE supply, so the rule "never
  USB with PoE" must stay. Next revision: an isolated PoE converter, or at
  least a warning on the case next to the USB port.
- **Charger input limit (verified).**
  - ILIM is R54 = 300 Ω, so the input limit is 355 / 300 ≈ 1.18 A typical
    (1.07 to 1.30 A).
  - The firmware asks for 1300 mA on PoE, so the pin limit wins. With 1 A
    charging plus the ESP and the radios, the charger may reach this limit
    and trim the charge current.
  - With the LEDs on PMID (item 1) they would also count.
  - Next revision: size R54 against the buck's 2 A and the LED budget.
  - The charge current limit itself is not affected and stays as set.
- **USB detection (verified).** The charger's D+ and D− are shorted together
  (DCP), so the charger itself would allow 3.25 A. The firmware already
  limits the input to 500 mA when PoE is absent. Keep that.
- **VBUS pin trace (verified).** U12 VBUS reaches C82 and the `/5V` trunk
  over a 0.254 mm trace about 2 mm long, carrying up to about 1.2 A. It works
  (charging at 1 A measured), but widen it next time.
- **PA default state (verified).** TXEN and RXEN have 100 kΩ pull-downs at
  the AT2401C (R41, R43), so the PA is off during boot, in deep sleep and if
  the ESP resets.

## 14. Test points for the next revision

- Rails: VBAT, SYS, PMID, `/5V`, `/3v3`, ground. Today only VBAT and ground
  have pads.
- Current links: 0 Ω (or a solder jumper) in the battery lead and in 3.3 V.
- Programming and debug: UART0 TX/RX, GPIO28 (boot), CHIP_PU, USB D+/D−.
- Signals: SX1281 DIO1 and BUSY, charger INT, QON, LED data after the
  shifter.

## Sleep budget

Deep sleep on battery, with the PHY powered down, the LEDs dark and the GPS
in standby:

| Load | Now | After the current-board steps | Next revision |
|---|---|---|---|
| W5500 (power down) | 13 mA (data sheet) | 13 mA | ≈ 0 (load switch) |
| LED2 power LED | 1.3–1.5 mA | 0 (R50 removed) | 0 |
| Charger boost, no load | unknown (assumption: ≈ 1 mA) | 0 (OTG off) | 0 |
| Charger ADC: REGN and TS divider | ≥ 0.15 mA | ≈ 0 (one-shot) | ≈ 0 |
| GPS standby | 0.05 mA | 0.05 mA | 0.03 mA (backup mode) |
| Charger quiescent, BATFET on | 0.03 mA | 0.03 mA | 0.03 mA |
| 3.3 V buck quiescent | 0.035 mA | 0.035 mA | 0.035 mA |
| ESP32-C5 deep sleep | 0.012 mA | 0.012 mA | 0.012 mA |
| SX1281 sleep, AT2401C off | ≈ 0.002 mA | ≈ 0.002 mA | ≈ 0.002 mA |
| **Total** | **≈ 15.7 mA** | **≈ 13.1 mA** | **≈ 0.11 mA** |
| Days on 2000 mAh | ≈ 5 | ≈ 6 | months; self-discharge dominates |

The W5500 is the whole story on the current board: nothing but item 2 moves
the deep-sleep runtime by more than a few percent.

**The firmware's deep sleep today is not this table.** So that the base
station can wake it, the timer light-sleeps with the LoRa radio receiving
(`firmware/src/rest.cpp`):

- The SX1281 receiving on its LDO adds about 12 mA (item 8).
- The AT2401C's LNA with RXEN high adds more. Its current is not verified,
  since the data sheet was not available.
- Each 10 s nap ends in a 300 ms wake-up, about 0.5 mA on average.

That puts it at about 25 to 35 mA (assumption: estimated, not measured), so
about 2.5 to 3.5 days on 2000 mAh. The timer turns itself off (ship mode)
after 6 hours of it anyway. The table above applies only to a sleep that
gives up LoRa wake-up.

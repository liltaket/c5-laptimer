# Ideas for the next board revision

Things the current board (C5Timer) makes hard, gathered while writing the
firmware. Currents are data sheet figures unless marked measured.

## Power

The timer has no power button. On battery it can only rest (about 50 mA,
estimated), sleep deeper with the Ethernet chip still powered (about 15 mA),
or go off in the charger's ship mode (about 12 µA), from which only PoE or
USB power wakes it. Most of the gap between the last two is parts that cannot
be switched off.

- **Switch the W5500 off.** Its power down mode still draws 13 mA (W5500
  data sheet, 5.4), the largest current left when the timer sleeps. A load
  switch on its 3.3 V, driven by the ESP, would cut it to nothing. Hold its
  SPI and reset lines low while it is unpowered.
- **Make the red power LED optional.** LED2 with R50 (1 kΩ) on 3.3 V draws
  about 1.3 mA all the time. Use a solder jumper, or drive it from a GPIO.
- **LoRa wake on an LP GPIO.** SX1281 DIO1 is on GPIO25, which cannot wake
  the ESP from deep sleep. Only GPIO0-6 are LP GPIOs on the ESP32-C5. With
  DIO1 on one of them, the base station could wake a sleeping timer at once.
- **The amplifier's receive mode.** The AT2401C needs RXEN high to receive,
  which keeps its LNA on. Check whether a receive path without it (a bypass,
  or the SX1281's DIO2/DIO3 switching RXEN itself) is sensitive enough to
  listen for a wake packet while asleep.
- **A way to turn it on without plugging in power.** The BQ25895's QON pin
  (pin 12) is unconnected. A reed switch on it would let a magnet turn the
  timer on from ship mode through a closed case, with no hole.
- **The charger's INT pin to an LP GPIO**, so plugging in power or a fault
  wakes the ESP without polling.
- **A load switch on the LED rail.** 17 WS2812B draw about 1 mA each even
  when dark whenever the 5 V net is up.
- **The 5 V boost on battery.** The BQ25895 reports OTG with no fault, but
  the 5 V net stays dead on battery (measured: VBUS ADC at its floor). Check
  whether the PoE buck (LMR38020) or D4 loads or backfeeds the net.
- **A GPS power switch, or V_BCKP.** The SAM-M10Q sits on 3.3 V with RESET_N,
  EXTINT and V_BCKP unconnected. Software standby (about 0.05 mA) works
  (measured), but V_BCKP from the battery would keep its almanac through a
  full power off and give hot starts after ship mode.
- **Discharge current sense.** The BQ25895 ADC measures only the charge
  current, so the timer cannot tell what it draws on battery. A shunt
  monitor (for example INA219 on the I2C bus) would make every power saving
  measurable.
- **No extra low-power MCU needed**, as long as the wake sources (LoRa DIO1,
  charger INT, a button, PoE sense, already on GPIO1) are on LP GPIOs. The
  ESP32-C5's own LP core runs in deep sleep at about 12 µA (ESP32-C5 data
  sheet, table 5-12) and can watch them.
- **Regulators.** The 3.3 V buck (TLV62569) already has a low quiescent
  current; it is not worth changing on its own. Switching off the loads
  above saves far more.

#!/usr/bin/env python3
"""Writes an image to the modem board (ESP8285) through the base station.

    python3 flash_modem.py --port /dev/cu.usbmodemXXXX image.bin

The base station must run station/ firmware. It is switched to passthrough,
the modem is sent ExpressLRS's bootloader command (both the modem firmware
and ExpressLRS obey it), esptool writes the image at 0 in one session and
starts it, and the base station is restarted.

The same restores ExpressLRS from a full flash dump of the receiver. Needs
esptool (4.x or 5.x) and pyserial.
"""
import argparse
import glob
import subprocess
import sys
import time

import serial

BOOTLOADER = bytes([0xEC, 0x04, 0x32, 0x62, 0x6C, 0x0A])   # CRSF "bl" (modem_frame.h: kBaud)
MODEM_BAUD = 420000


def esptool(*args):
    return subprocess.run([sys.executable, "-m", "esptool", *args], check=False).returncode


def ports():
    return set(glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/ttyACM*"))


def restart_station(port):
    """Out of passthrough: a 1200 baud touch restarts the S3, into its ROM
    loader or (sometimes) straight back into the base station. From the
    loader a watchdog reset starts the base station (the RTS reset often
    lands in the loader again). True once it runs again."""
    try:
        serial.Serial(port, 1200).close()
    except Exception:   # the port goes away as the S3 restarts (termios or serial errors)
        pass
    gone = False
    end = time.time() + 15
    while time.time() < end:
        now = ports()
        gone = gone or port not in now
        loader = sorted(now - {port})
        if loader:
            time.sleep(0.5)
            return esptool("--chip", "esp32s3", "--port", loader[0], "--before", "no_reset", "--after",
                           "watchdog_reset", "chip_id") == 0
        if gone and port in now:
            return True
        time.sleep(0.2)
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", required=True, help="the base station's USB serial port")
    ap.add_argument("image", help="image to write at 0 (modem/.pio/build/nano_rx/firmware.bin or a full dump)")
    args = ap.parse_args()

    with serial.Serial(args.port, 115200, timeout=0.5) as s:
        time.sleep(0.2)
        s.write(b"passthrough\n")
        s.flush()
        time.sleep(0.3)
    with serial.Serial(args.port, MODEM_BAUD, timeout=0.2) as s:   # the bridge follows this baud rate
        time.sleep(0.2)
        s.write(BOOTLOADER)
        s.flush()
        time.sleep(0.8)
    code = esptool("--chip", "esp8266", "--port", args.port, "--baud", "115200", "--before", "no_reset",
                   "--after", "soft_reset", "write_flash", "-fm", "dout", "0x0", args.image)
    if code:
        # Untried: esptool's stub, or the ROM loader, should still answer. A
        # half-written image does not start, so after a power cycle nothing would.
        sys.exit("esptool failed: leave the base station's power on and run this again. If the modem does not "
                 "answer then, turn the power off and on; if it stays silent, its image is half-written and needs "
                 "the receiver's button")

    if not restart_station(args.port):
        sys.exit("modem written; restart the base station by unplugging it")
    print("modem written, base station restarting")


if __name__ == "__main__":
    main()

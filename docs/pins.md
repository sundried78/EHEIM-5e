# ESP-12F pins in the EHEIM 5e filter head

Found on 2026-12-18 by disassembling EHEIM's official server firmware 1.0.32 (`EHEIM_Platform_Server_Firmware.ino.bin`)
with Ghidra 12.2 (Xtensa). The scripts are in `tools/ghidra/`. EHEIM's image itself is not in this repo.

The same image runs on every EHEIM digital device. A device-type byte picks the branch in the start-up code:
0 = light controller, **1 = filter**, 2 = heater, 3 = feeder, 4 = chiller.

## Filter branch

| Pin | Use in EHEIM's code | Notes |
|---|---|---|
| GPIO1 / GPIO3 | UART0 TX / RX to the pump controller (PIC), 115200 8N1 | confirmed on the bench and in the filter |
| GPIO12 | LED **blue**, `analogWrite` 0-1023 | lit alone when connected to the home WiFi |
| GPIO13 | LED **green**, `analogWrite` | second calibration result; green after a touch reset |
| GPIO15 | LED **red**, `analogWrite` | blinks alone on errors (e.g. missing website) |
| GPIO14 | touch key, `INPUT`, reads **low while touched**, falling-edge interrupt | a long hold restores the defaults |
| GPIO16 | `OUTPUT`, set **high** at start-up | role unknown, see below |
| GPIO4 / GPIO5 | bit-banged I2C, set up for every device type | probably the external EEPROM (`/eepromDumpExt`) |
| GPIO2 | output on the feeder only | not used by the filter |

LED brightness: each channel is scaled by `sysLED / 100` (EHEIM's "system LED brightness", 100 on this filter). Colors
EHEIM uses: blue = connected, red + blue (purple) during network setup, white = all three, red blinking = error.
The user reported: solid blue when connected, flashing white after a long touch (defaults restored). Under our firmware
without LED code the LED is solid green (pins left as inputs).

## The GPIO16 incident (2026-12-18, 01:38-01:42)

A build with the LED, the touch key and GPIO16 driven high (as EHEIM's start-up does) cut the link to the pump: no
answers for 3.5 minutes, and the touch key read "pressed" all the time. The filter outlet kept drawing 15 W, so the pump
probably kept running. Going back to the build without these pins restored the link at once; the pump went through a
start-up phase (mode raw `0x6001` / `0x2001`, 65-75 Hz) and then ran normally.

Likely explanation (not proven): EHEIM's firmware can switch the pump link between USB and WLAN (debug page: "USB is
active! Filter communication over WLAN is deactivated"), and GPIO16 may be that switch. **Don't drive GPIO16** until
its role is known. `components/eheim_5e/status_led.yaml` leaves it out.

## How to rerun the analysis

1. Convert the image to an ELF: `python3 tools/ghidra/mkelf.py server.bin app.elf` (segments from offset 0x1000).
2. Import into Ghidra headless with processor `Xtensa:LE:32:default` (Ghidra 12.2 needs Java 25) and run
   `GpioScan.java` (functions using the GPIO registers and their callers). The other scripts dig into what it finds:
   `PinUse.java` (start-up function, pin writes), `Led.java` (LED color function, touch interrupt), `Ctx.java` (code
   around each LED color call). Function addresses are for 1.0.32.

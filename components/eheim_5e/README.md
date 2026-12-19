# EHEIM professionel 5e: ESPHome firmware (experimental)

For the 600T (type 2178). Replaces the firmware of the WiFi chip in the filter head. **Runs in the real filter since
2026-12-18** (installed over WiFi through EHEIM 1.0.21's own `/update`, mode control on since 00:49). The pump answers:
flow, frequency, run hours and service hours match EHEIM's values. The first real mode command (bio day flow at 08:00)
was still pending when this was written. Pins for the LED and touch key are in `docs/pins.md`; that code is parked in
`status_led.yaml` and not included.

## What is known (2026-12-16)

| Fact | Source | Confidence |
|---|---|---|
| WiFi chip is an ESP-12F (ESP8266, 4 MB) | stock web app puts device type 4 in its `ESP12F` class; stock image is an ESP8266 image | high, board not seen |
| A separate PIC drives the pump | stock firmware strings (`/picUpdate`, "PIC SW Version") | high |
| Pump data has the 3e's field list, flow table and flow formula | stock debug-page labels; live values (339 x 0.6 = 203 l/h, web app formula: 204) | high |
| ESP speaks 3e-style `0x55` frames at 115200 8N1 | stock 1.0.32 on a Wemos D1 (2026-12-17) keeps sending `55 FF 04 01 00`, the 3e's "firmware?" request. The 3e notes have length `05`; ours now sends stock's version | framing confirmed |
| Stock's requests: `55 FF 04 01`, `55 60 05 20 01`, `55 60 05 13 00`, then `55 60 05 14 00` every ~0.4 s; one extra `00` after each frame | same board answered by `pump_bench.py` (2026-12-17) | confirmed |
| `14` returns the same 51-byte block as `13` | changing only its pump-on byte to 0 makes stock send `20 01` (2026-12-17) | high |
| `20 01` switches the pump on | stock sends it every 2.3 s while that byte is 0, and stops when it's 1 | confirmed; `20 00` as "off" is **inferred** |
| Stock also asks for the type (`16`), about 70 s after start | same board | confirmed |
| `61 00` and `69 00` | sent now and then, also when acknowledged; stock works without an answer | **unknown** |
| ESP sends on GPIO1 and receives on GPIO3 | same board: its USB port is wired to these two, and stock reacts to our answers | high |
| The 600T's heater has its own button, display, thermostat and mains lead | EHEIM manual, chapters 5 and 7 | high; this firmware doesn't touch it |
| LED: red GPIO15, green GPIO13, blue GPIO12 (PWM); touch key GPIO14 (low while touched); GPIO16 set high at start | EHEIM's code, filter branch (Ghidra, 2026-12-18), see `docs/pins.md` | high for the pins; GPIO16's role unknown |
| Driving GPIO16 high cuts the link to the pump | our LED build in the filter, 2026-12-18 | observed once |

Stock can switch the pump link between USB and WLAN, so a GPIO may have to be set before the PIC answers.

## What it does

Always: flow, target flow, frequency, mode, error, run time, service hours, low-flow warning.

### Filter condition (instead of service hours)

The pump's own service field stays at 4320 h (6 months) and doesn't count down, and EHEIM's firmware showed nonsense
from it. The 5e has no flow sensor: the pump controller estimates flow from the motor and speeds up until the
estimate matches the target. A clogging filter, or gas in the pump head, lowers the flow per revolution, so the pump
needs more speed for the same flow. `eheim_health.h` turns that into:

| Entity | Meaning |
|---|---|
| Regelreserve (%) | how far the pump is from full speed (75 Hz) at the current target, relative to a clean filter. 100 % = clean, 0 % = the target needs full speed or more |
| Frequenz bei sauberem Filter | what a clean filter needs for the current target |
| Reinigung nötig | no reserve for 6 h; clears after an hour above 50 % or with the button |
| Gasverdacht | the condition fell by a third or more within 6 h. Dirt builds up over weeks, gas within hours, and venting or a restart fixes gas at once |
| Reinigung erledigt (button) | press after cleaning: 30 min to settle, then the first full hour at each flow step becomes its clean reference |

The clean reference is per flow step, because flow per Hz is not constant (EHEIM's table: 400 l/h at about 47 Hz,
1065 l/h at 75 Hz). Until a step is learned it is scaled from the nearest learned step along a default curve
(30 Hz + flow / 23.75), and any later hour that holds a target at a lower frequency improves it. Pulse mode changes
step every few minutes, so it never completes a learning hour. Gas and dirt both lower the flow estimate, so only the
speed of the change tells them apart. Tests: `tests/test_health.cpp`.

Like stock, it sends `20 01` (probably "pump on") at start and whenever the pump reports that it's off. `start_pump: false`
turns that off. It asks for the pump type three times but doesn't need an answer.

With `controls:` uncommented (no other commands are sent otherwise):

| Stock function | Here |
|---|---|
| Constant flow, manual (+/-) | pump's own mode, 3e commands |
| Pulse, 10-300 s | pump's own mode, 3e command. The 3e software only offers 5-100 s, so longer times are untested |
| Bio with free day/night times | run by the ESP, which sends the day or night flow at the switch time. The 3e's own bio mode is fixed at 12 h |
| Minimum/maximum flow | new; limits every mode except manual |
| Heater | new, optional, see `heater.yaml`: probe in the tank plus the heater's outlet |

Settings are stored on the chip and start with what stock was set to on 2026-12-16. Commands are only sent when
the pump isn't already doing what it should. Without a clock, bio runs the day flow.

Not available: pump on/off and feeding pause (command probably `20`, not proven), status LED and touch reset (pins known,
see `docs/pins.md`, code untested),
e-mail alerts, linking to other EHEIM devices.

## Bench test (ESP8266 board with 4 MB, e.g. Wemos D1 mini)

Keep the board off the home WiFi while it runs EHEIM's image: EHEIM devices link up and can push firmware to
each other.

1. Download EHEIM's two files (version 1.0.32 on 2026-12-16; keep them out of the repo) and flash both:

   ```
   BASE=http://software.eheim.com/eheimdeviceplatform/Firmware-Files
   curl -o server.bin $BASE/Firmware-Server/EHEIM_Platform_Server_Firmware.ino.bin
   curl -o website.bin $BASE/Firmware-Website/EHEIM_Platform_Website_Firmware.spiffs.bin
   esptool --port PORT erase-flash
   esptool --port PORT write-flash 0 server.bin 0x200000 website.bin
   ```

   0x200000 is inferred from the website file's size (the usual 4 MB layout with a 2 MB file system). If the
   web page doesn't load, upload `website.bin` on the board's own `/update` page, named `*.spiffs.bin`.
2. `pip install pyserial`, then `python bench/pump_bench.py PORT`. If the board is on another PC, run
   `python -m esp_rfc2217_server -p 4000 COM3` there (from `pip install esptool`; no password, so stop it afterwards)
   and use `rfc2217://PC:4000` as PORT. Frames starting `55 60` confirm protocol and
   pins. Silence proves nothing: a blank board may not know it's a filter.
3. If it talks: join the board's own WiFi, open its web page, and switch through constant, bio, pulse, manual and
   pause. Compare the logged frames with `eheim_control.h`. Pause gives the missing on/off command.
4. Flash `eheim-5e-bench.yaml` on the same board and run `pump_bench.py` again, also with `--no-type --off`. It should
   appear in HA. This version has `controls:` and writes its log into the serial line (`debug_serial`), so the
   simulator shows both. **Never flash it into the filter**: the log would go to the pump controller.
5. Optional: test both upload directions (stock `/update` page to ours, our web page to stock).

## Before flashing

1. Have a spare filter running on the tank. Switch off the heater's outlet.
2. Unplug everything, open the head, confirm the ESP-12F, find the PIC, trace its UART to the ESP pins.
3. With stock running, listen on that line with a 3.3 V USB-serial adapter (RX and GND only). Look for
   `55 60 05 13 00` and replies starting `55 60 37 10`. If they aren't there, stop: the protocol differs.
4. Back up the whole flash over serial, twice, and compare:
   `esptool --port PORT read-flash 0 0x400000 stock-1.bin`. It holds WiFi passwords and probably keys unique
   to this unit, so store it outside the repo.
5. Flash over serial, not through the filter's `/update` page. That page gives no backup and no way back if
   the new firmware doesn't start.
6. Run read-only for a few days. Compare flow and frequency with the stock values before uncommenting `controls:`.

## Going back

Write the backup: `esptool --port PORT write-flash 0 stock-1.bin`. EHEIM's public image
(`http://software.eheim.com/eheimdeviceplatform/Firmware-Combined/firmwareUpdate.eheimdigital`) is a newer
version, and may not restore the unit-specific data.

## Tests

`g++ -std=c++17 -Wall -Wextra -o /tmp/t tests/test_protocol.cpp && /tmp/t`

Protocol notes: [eheim-3e-esphome](https://github.com/apocalipse2701/eheim-3e-esphome) and
[eheim-3e-esphome-eclairage](https://github.com/apocalipse2701/eheim-3e-esphome-eclairage) (MIT, tested on a 3e 2076).

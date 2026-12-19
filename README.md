# EHEIM-5e

ESPHome replacement firmware for the WiFi chip (ESP-12F) in an **EHEIM professionel 5e** canister filter, so it works
with Home Assistant directly: no cloud, no extra integration, encrypted native API. It talks to the pump controller over
the same serial protocol as EHEIM's own firmware. Includes a dashboard card.

> **Experimental, unofficial, at your own risk.** Not affiliated with or endorsed by EHEIM. Replacing the firmware may
> void your warranty, and a filter that stops pumping can harm your livestock. So far it runs in one filter
> (5e 600T, type 2178, pump firmware 6.1). Keep a way back: EHEIM's own `server.bin` can be uploaded again through this
> firmware's web page.

## What works

| | Status |
|---|---|
| Flow, target flow, pump frequency, mode, errors, run hours, service hours | working in a real filter |
| Low-flow warning (e.g. air or gas in the pump) | working |
| Filter condition: control reserve, cleaning needed, gas suspected (replaces the pump's service hours, which don't count down) | new 2026-12-19, see the component README |
| Modes: constant, bio (free day/night times), pulse, manual; min/max flow | in use; mode commands follow EHEIM's 3e protocol, see the component README |
| Fallback WiFi network if the home WiFi can't be reached | built in |
| Status LED and touch key | pins known (`docs/pins.md`), code parked and untested |
| Heater thermostat (tank probe + the heater's outlet, switched through HA) | optional package `heater.yaml`, untested |
| Pump on/off, feeding pause | not available |

## Install

1. Read `components/eheim_5e/README.md` (protocol facts, bench test, rollback).
2. Copy `examples/eheim-5e.yaml` and `examples/secrets.example.yaml` (as `secrets.yaml`) into your ESPHome folder and
   fill in the secrets. The example loads the component from this repo:
   ```yaml
   external_components:
     - source: github://sundried78/EHEIM-5e@main
       components: [eheim_5e]
   ```
3. Build it and install it **over WiFi through EHEIM's own updater**: open `http://<filter address>/update`, choose the
   compiled `firmware.bin`, renamed so it ends in `.ino.bin` (EHEIM's updater picks the file type by its name). This is
   how it was installed on 2026-12-18 (filter firmware 1.0.21).
4. Add the device in Home Assistant (ESPHome integration, with your API encryption key).

Start with `controls:` commented out (read-only, keeps the pump on), compare the values with what EHEIM showed, then
enable controls.

## Dashboard card

`card/filter-card.yaml` with `card/filter-5e.svg` (copy it to `/config/www/eheim-5e/`): an illustration with live flow,
target and pump speed, a status dot (blue OK, amber low flow, red fault), warnings, the mode with only its settings,
a 48 h graph, the control reserve and a "Gereinigt" button (asks first). Needs card-mod, Mushroom and mini-graph-card from HACS. Labels are German for now.

## Repository

| Path | What |
|---|---|
| `components/eheim_5e/` | the ESPHome external component, its README, tests, bench simulator, optional heater and status-LED packages |
| `examples/` | filter config, bench config (Wemos D1 with a simulated pump), secrets template |
| `card/` | dashboard card and illustration |
| `docs/pins.md` | ESP pins in the filter head (LED, touch key, GPIO16 warning) |
| `tools/ghidra/` | scripts used to find the pins in EHEIM's firmware (for interoperability) |

EHEIM's firmware images are not part of this repo. License: MIT.

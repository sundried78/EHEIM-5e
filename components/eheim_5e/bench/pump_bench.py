"""Simulated pump for an ESP8266 board on USB. Needs pyserial. Usage: python pump_bench.py PORT [--no-type] [--off]
PORT is e.g. COM3, /dev/ttyUSB0 or a network port such as rfc2217://HOST:4000.
--no-type: don't answer the type request, as the 5e may do. --off: start with the pump switched off.
Prints everything except the routine data polls, plus the log text of eheim-5e-bench.yaml. Copy in pump_log.txt."""
import re
import struct
import sys
import time

FLOW = [400, 470, 540, 600, 650, 700, 745, 785, 825, 865, 905, 945, 985, 1025, 1065]
NAMES = {0x01: "firmware?", 0x13: "data?", 0x14: "data 2?", 0x16: "type?", 0x20: "on/off (guess)", 0x22: "key",
         0x24: "set mode", 0x25: "set pulse", 0x26: "set bio", 0x28: "constant flow", 0x4A: "set clock"}


class Pump:
    on, mode, step, freq = 1, 4, 0, 5000

    def __init__(self, options=()):
        self.on = int("--off" not in options)
        self.silent = {0x16} if "--no-type" in options else set()

    def data(self):
        freq = self.freq if self.on else 0
        flow = int(FLOW[self.step] / 0.6) if self.on else 0
        block = struct.pack("<7h6BhH4B6hiihB", freq, self.freq, 900, 950, 900, 1390, flow, 50, 0, 50, self.on, 0, 0,
                            0, self.mode, 0, 0, self.step, 0, 0, 0, self.freq, 0, 0, 0, 1000, 1000, 4000, 6)
        return bytes([0x55, 0x60, 55, 0x10]) + block

    def reply(self, f):
        cmd, d = f[3], f[4:] + bytes(2)
        if cmd == 0x01:
            return bytes([0x55, 0x60, 6, 0xFF, 3, 80])
        if cmd in (0x13, 0x14):
            return self.data()
        if cmd not in NAMES or cmd in self.silent:
            return None
        if cmd == 0x20:
            self.on = int(d[0] != 0)
        elif cmd == 0x22:
            self.freq += 100 if d[0] == 2 else -100
        elif cmd == 0x24:
            self.mode = d[0] | d[1] << 8
        elif cmd == 0x25:
            self.mode = 8
        elif cmd == 0x26:
            self.mode = 4
        elif cmd == 0x28 and d[0] < len(FLOW):
            self.mode, self.step = 1, d[0]
        return bytes([0x55, 0x60, 6, 0x90, cmd, 78 if cmd == 0x16 else 0])


def frames(buf):
    """Split complete frames off buf; returns (frames, other bytes, rest). Stock adds one 00 after each frame."""
    out, other = [], bytearray()
    while buf:
        if buf[0] == 0x55 and (len(buf) < 4 or (buf[1] in (0x60, 0xFF) and buf[2] >= 4)):
            if len(buf) < 4 or len(buf) < buf[2]:
                break
            out.append(bytes(buf[: buf[2]]))
            buf = buf[buf[2] :]
        else:
            if buf[0]:
                other.append(buf[0])
            buf = buf[1:]
    return out, bytes(other), buf


def main():
    import serial

    port = serial.serial_for_url(sys.argv[1], 115200, timeout=0.05, do_not_open=True)
    port.dtr = port.rts = False  # otherwise the board is held in reset or flash mode
    port.open()
    pump, buf, text, seen, polls = Pump(sys.argv[2:]), b"", b"", set(), 0
    with open("pump_log.txt", "w") as log:

        def say(text):
            line = f"{time.strftime('%H:%M:%S')} {text}"
            print(line, flush=True)
            log.write(line + "\n")
            log.flush()

        say("ready")
        while True:
            found, other, buf = frames(buf + port.read(256))
            *lines, text = (text + other).split(b"\n")
            for line in lines:
                line = re.sub(rb"\x1b\[[0-9;]*m", b"", line).strip()
                if b"aquaLEDs.de UG CONF" in line:
                    say("--- board started (EHEIM firmware) ---")
                elif re.fullmatch(rb"\[[A-Z]+\].*", line):  # ESPHome log; everything else is start-up noise
                    say("    | " + line.decode("utf-8", "replace"))
            if text and not found and not other:  # no line end for a while: unexpected bytes, not log text
                if len(text) <= 20:
                    say("other bytes     " + text.hex(" "))
                text = b""
            for f in found:
                answer = pump.reply(f)
                if answer:
                    port.write(answer)
                poll = f[3] in (0x13, 0x14)
                polls += poll
                if not poll or f[3] not in seen:
                    say(f"{NAMES.get(f[3], 'UNKNOWN'):<15} {f.hex(' ')}")
                elif polls % 100 == 0:
                    say(f"({polls} data polls so far)")
                seen.add(f[3])


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass

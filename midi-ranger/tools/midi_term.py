#!/usr/bin/env python3
"""
midi_term.py - poke MIDI at midi-ranger and decode what comes back.

    # NUCLEO-H753ZI over the ST-LINK virtual COM port (stm32-vcp build, 115200):
    tools/midi_term.py --serial /dev/cu.usbmodemXXXX --demo

    # Anything that speaks raw MIDI bytes over TCP (default 127.0.0.1:5678),
    # e.g. an emulator or a future desktop bridge:
    tools/midi_term.py              # interactive
    tools/midi_term.py --demo       # play the four chord examples and exit

    # Send a setup to the board: the .syx from the plug-in's "Export for board..." button
    # (settings + every out's patterns). Any SysEx tool can send the same file through a
    # USB-MIDI interface into the board's MIDI IN.
    tools/midi_term.py --serial /dev/cu.usbmodemXXXX --send midi-ranger.syx

Notes use C4 = 60 (so C3 = 48). Interactive commands:

    c3 f3            press these keys together, hold, release
    on c3 / off c3   single note on / off
    hold 400         how long `c3 f3`-style presses are held (ms, default 300)
    ch 2             MIDI channel for what you send (1-16)
    raw 90 3c 64     send raw hex bytes
    clock 24         send N clock pulses (0xF8)
    start / stop     transport
    demo             play the spec examples
    quit
"""
import argparse
import os
import re
import socket
import sys
import threading
import time

NOTE_NAMES = ["C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"]
NOTE_RE = re.compile(r"^([a-gA-G])([#b]?)(-?\d+)$")
SEMITONE = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}


def note_name(n):
    return f"{NOTE_NAMES[n % 12]}{n // 12 - 1}"


def parse_note(tok):
    if tok.isdigit():
        return int(tok)
    m = NOTE_RE.match(tok)
    if not m:
        raise ValueError(f"not a note: {tok}")
    letter, acc, octave = m.groups()
    n = SEMITONE[letter.lower()] + (1 if acc == "#" else -1 if acc == "b" else 0)
    return n + (int(octave) + 1) * 12


class SerialLink:
    """Raw serial port with the same sendall()/recv() surface as a socket (stdlib only)."""

    def __init__(self, path, baud):
        import termios
        import tty

        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)
        attrs = termios.tcgetattr(self.fd)
        speed = getattr(termios, f"B{baud}")
        attrs[4] = attrs[5] = speed
        attrs[2] |= termios.CLOCAL | termios.CREAD
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)

    def sendall(self, data):
        view = memoryview(data)
        while view:
            n = os.write(self.fd, view)
            view = view[n:]

    def recv(self, n):
        return os.read(self.fd, n)


REALTIME = {0xF8: "Clock", 0xFA: "Start", 0xFB: "Continue", 0xFC: "Stop",
            0xFE: "ActiveSensing", 0xFF: "Reset"}


class Decoder:
    """Minimal MIDI stream decoder, mirroring src/core/midi_parser.c."""

    def __init__(self):
        self.running = 0
        self.data = []
        self.sysex = None

    def feed(self, b):
        if b >= 0xF8:
            return REALTIME.get(b, f"RT {b:02X}")
        if b == 0xF0:
            self.sysex = [b]
            return None
        if b == 0xF7 and self.sysex is not None:
            s = " ".join(f"{x:02X}" for x in self.sysex + [b])
            self.sysex = None
            return f"SysEx {s}"
        if b & 0x80:
            self.sysex = None
            self.running, self.data = b, []
            return None
        if self.sysex is not None:
            self.sysex.append(b)
            return None
        if not self.running:
            return None
        self.data.append(b)
        need = 1 if (self.running & 0xF0) in (0xC0, 0xD0) else 2
        if len(self.data) < need:
            return None
        st, d = self.running, self.data
        self.data = []
        kind, ch = st & 0xF0, (st & 0x0F) + 1
        if kind == 0x90 and d[1] > 0:
            return f"ch{ch:<2} NoteOn  {note_name(d[0]):<4} ({d[0]:3}) vel {d[1]}"
        if kind in (0x80, 0x90):
            return f"ch{ch:<2} NoteOff {note_name(d[0]):<4} ({d[0]:3})"
        if kind == 0xB0:
            return f"ch{ch:<2} CC {d[0]} = {d[1]}"
        return f"ch{ch:<2} {st:02X} " + " ".join(f"{x:02X}" for x in d)


def reader(sock, t0):
    dec = Decoder()
    clocks = 0
    while True:
        try:
            chunk = sock.recv(256)
        except OSError:
            return
        if not chunk:
            print("\n[connection closed]")
            return
        for b in chunk:
            msg = dec.feed(b)
            if msg == "Clock":
                clocks += 1  # don't flood the terminal
                if clocks % 24:
                    continue
                msg = f"Clock x24 (total {clocks})"
            if msg:
                print(f"  <- {time.monotonic() - t0:8.3f}s  {msg}", flush=True)


class Sender:
    def __init__(self, sock):
        self.sock = sock
        self.ch = 0
        self.hold_ms = 300
        self.vel = 100

    def send(self, *data):
        self.sock.sendall(bytes(data))

    def on(self, n):
        self.send(0x90 | self.ch, n, self.vel)

    def off(self, n):
        self.send(0x80 | self.ch, n, 0)

    def press(self, notes):
        print("  -> " + " ".join(note_name(n) for n in notes))
        for n in notes:
            self.on(n)
            time.sleep(0.003)  # human-ish key spread
        time.sleep(self.hold_ms / 1000)
        for n in notes:
            self.off(n)
        time.sleep(0.15)

    def demo(self):
        for label, keys in [
            ("1 key  -> C major", "c3"),
            ("2 keys -> C minor", "c3 f3"),
            ("3 keys -> C7", "c3 e3 f4"),
            ("4 keys -> Cm7", "c3 g4 a4 d5"),
        ]:
            print(f"\n{label}")
            self.press([parse_note(t) for t in keys.split()])


def sysex_messages(data):
    """The complete F0 ... F7 messages in `data` (anything between them is skipped)."""
    msgs, cur = [], None
    for b in data:
        if b == 0xF0:
            cur = [b]
        elif cur is not None:
            cur.append(b)
            if b == 0xF7:
                msgs.append(bytes(cur))
                cur = None
    return msgs


def describe(msg):
    if len(msg) > 5 and msg[1:4] == bytes([0x7D, ord("M"), ord("R")]):
        if msg[4] == 0x01:
            return "settings"
        if msg[4] == 0x02 and len(msg) > 8:
            return f"pattern, out port {msg[5]}, part {msg[6] + 1}/{msg[7]}"
    return "SysEx (not midi-ranger's)"


def send_syx(sock, path, gap_ms):
    """Send a .syx file one message at a time, `gap_ms` apart (the receiver applies each at F7)."""
    with open(path, "rb") as f:
        msgs = sysex_messages(f.read())
    if not msgs:
        sys.exit(f"{path}: no SysEx messages in it")
    for i, m in enumerate(msgs):
        sock.sendall(m)
        print(f"  {i + 1:2d}/{len(msgs)}  {len(m):4d} bytes  {describe(m)}")
        time.sleep(gap_ms / 1000.0)
    print(f"sent {len(msgs)} messages, {sum(len(m) for m in msgs)} bytes")


def handle(cmd, s):
    toks = cmd.split()
    if not toks:
        return True
    op = toks[0].lower()
    if op in ("quit", "exit", "q"):
        return False
    if op == "demo":
        s.demo()
    elif op == "on":
        s.on(parse_note(toks[1]))
    elif op == "off":
        s.off(parse_note(toks[1]))
    elif op == "hold":
        s.hold_ms = int(toks[1])
    elif op == "ch":
        s.ch = (int(toks[1]) - 1) & 0x0F
    elif op == "raw":
        s.send(*(int(t, 16) for t in toks[1:]))
    elif op == "clock":
        for _ in range(int(toks[1]) if len(toks) > 1 else 24):
            s.send(0xF8)
            time.sleep(0.02)
    elif op == "start":
        s.send(0xFA)
    elif op == "stop":
        s.send(0xFC)
    else:
        s.press([parse_note(t) for t in toks])
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5678)
    ap.add_argument("--serial", metavar="DEV",
                    help="talk to the board over its USB serial port (e.g. the Nucleo's ST-LINK VCP)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--demo", action="store_true", help="play the spec examples and exit")
    ap.add_argument("--send", metavar="FILE.syx",
                    help="send a .syx file (e.g. the plug-in's 'Export for board') and exit")
    ap.add_argument("--gap", type=int, default=50, metavar="MS",
                    help="pause between SysEx messages with --send (default 50 ms)")
    args = ap.parse_args()

    if args.serial:
        try:
            sock = SerialLink(args.serial, args.baud)
        except (OSError, AttributeError) as e:
            sys.exit(f"can't open {args.serial} at {args.baud} baud ({e})")
    else:
        try:
            sock = socket.create_connection((args.host, args.port), timeout=5)
        except OSError as e:
            sys.exit(f"can't connect to {args.host}:{args.port} ({e}) - is anything listening there?")
        sock.settimeout(None)
    t0 = time.monotonic()
    threading.Thread(target=reader, args=(sock, t0), daemon=True).start()
    s = Sender(sock)

    if args.send:
        send_syx(sock, args.send, args.gap)
        time.sleep(0.3)  # let replies (if any) print
        return

    if args.demo:
        s.demo()
        time.sleep(0.3)
        return

    print("connected. type 'demo', or keys like 'c3 f3'. 'quit' to leave.")
    try:
        while True:
            try:
                line = input("> ")
            except EOFError:
                break
            try:
                if not handle(line, s):
                    break
            except (ValueError, IndexError) as e:
                print(f"  ? {e}")
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

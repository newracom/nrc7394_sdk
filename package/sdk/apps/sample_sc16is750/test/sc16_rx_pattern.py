#!/usr/bin/env python3
"""
RX test pattern for sample_sc16is750.

Sends numbered, checksummed lines into an SC16IS752 channel (USB-UART wired
to TXA/RXA or TXB/RXB) and checks the "[CH_x:...]" lines the sample prints on
the NRC7394 UART0 console.

  pip install pyserial

  # generate a file to paste / "send file" from a terminal
  python sc16_rx_pattern.py gen --ch A --lines 100 -o pattern_A.txt

  # Tera Term: log UART0 (File > Log), send pattern_A.txt on the SC16 port
  # (File > Send file, Binary off, Setup > Serial port > 300 msec/line), then
  python sc16_rx_pattern.py check ch_a.log --ch A --lines 100

  # automatic: send on COM5 (SC16 channel A), read the sample log on COM3
  python sc16_rx_pattern.py run --tx COM5 --log COM3 --ch A --lines 100

The sample reads RHR one byte per I2C access and sc16is750.c waits 1 ms after
each access, so it takes ~300 B/s; it also prints ~13 log bytes per byte.
Keep >= 300 ms between 48-char lines; faster input overruns the 64 B FIFO.

Line format (fixed length, <= 63 chars so it fits the sample's line buffer):
  A0001:<payload>:CK
  payload = printable ASCII rotated by the sequence number, CK = 2-hex sum.
"""
import argparse
import re
import sys
import threading
import time

LINE_RE = re.compile(r"\[CH_([AB]):(.*)\]")


def make_line(ch, seq, length):
    head = "%s%04d:" % (ch, seq % 10000)
    body_len = length - len(head) - 3
    body = "".join(chr(0x21 + (seq + i) % 94) for i in range(body_len))
    body = body.replace("[", "{").replace("]", "}")  # keep the log regex simple
    text = head + body
    ck = sum(text.encode()) & 0xFF
    return "%s:%02X" % (text, ck)


def check_line(text):
    if len(text) < 4 or text[-3] != ":":
        return False
    try:
        return (sum(text[:-3].encode()) & 0xFF) == int(text[-2:], 16)
    except ValueError:
        return False


def cmd_gen(a):
    with open(a.output, "w", newline="") as f:
        for seq in range(1, a.lines + 1):
            f.write(make_line(a.ch, seq, a.len) + "\r\n")
    print("wrote %d lines (%d chars + CRLF) to %s" % (a.lines, a.len, a.output))


def report(ch, sent, got):
    expected = {s[:5]: s for s in sent}
    seen, bad = set(), []
    for g in got:
        key = g[:5]
        if key in expected and g == expected[key] and check_line(g):
            seen.add(key)
        else:
            bad.append(g)
    missing = [k for k in expected if k not in seen]

    print("channel %s: sent %d, ok %d, missing %d, corrupt %d"
          % (ch, len(sent), len(seen), len(missing), len(bad)))
    for k in missing[:20]:
        print("  missing", k)
    for g in bad[:20]:
        print("  corrupt", repr(g))
    return not missing and not bad


def cmd_check(a):
    """Check a Tera Term log of the UART0 console against the pattern."""
    got = []
    with open(a.logfile, "rb") as f:
        for raw in f.read().split(b"\n"):
            m = LINE_RE.search(raw.decode("latin-1", "replace"))
            if m and m.group(1) == a.ch:
                got.append(m.group(2))
    sent = [make_line(a.ch, seq, a.len) for seq in range(1, a.lines + 1)]
    sys.exit(0 if report(a.ch, sent, got) else 1)


def cmd_run(a):
    import serial

    tx = serial.Serial(a.tx, a.baud, timeout=0.1)
    log = serial.Serial(a.log, a.log_baud, timeout=0.1)
    got = []
    stop = threading.Event()

    def reader():
        buf = b""
        while not stop.is_set():
            buf += log.read(4096)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                m = LINE_RE.search(raw.decode("latin-1", "replace"))
                if m and m.group(1) == a.ch:
                    got.append(m.group(2))

    t = threading.Thread(target=reader, daemon=True)
    log.reset_input_buffer()
    t.start()

    sent = [make_line(a.ch, seq, a.len) for seq in range(1, a.lines + 1)]
    # the sample turns each received byte into ~13 log bytes
    drain = max(2.0, len(sent) * a.len * 13.0 / (a.log_baud / 10.0) * 0.6)
    writes = (len(sent) + a.burst - 1) // a.burst
    print("sending %d lines, about %.0fs (Ctrl+C stops and reports)"
          % (len(sent), writes * a.gap_ms / 1000.0 + drain))
    t0 = time.time()
    done = 0
    try:
        for i in range(0, len(sent), a.burst):
            chunk = sent[i:i + a.burst]
            tx.write("".join(s + "\r\n" for s in chunk).encode())
            tx.flush()
            done = i + len(chunk)
            if done % 10 < len(chunk) or done == len(sent):
                print("  sent %d/%d, received %d" % (done, len(sent), len(got)))
            time.sleep(a.gap_ms / 1000.0)
        print("waiting %.0fs for the log to finish" % drain)
        time.sleep(drain)
    except KeyboardInterrupt:
        print("stopped")
        time.sleep(1.0)
    stop.set()
    t.join(1)

    print("%.1fs" % (time.time() - t0))
    sys.exit(0 if report(a.ch, sent[:done], got) else 1)


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)

    g = sub.add_parser("gen", help="write a pattern file")
    g.add_argument("--ch", choices="AB", default="A")
    g.add_argument("--lines", type=int, default=100)
    g.add_argument("--len", type=int, default=48, help="line length (<= 63)")
    g.add_argument("-o", "--output", default="pattern.txt")
    g.set_defaults(func=cmd_gen)

    c = sub.add_parser("check", help="verify a saved UART0 log (Tera Term)")
    c.add_argument("logfile")
    c.add_argument("--ch", choices="AB", default="A")
    c.add_argument("--lines", type=int, default=100)
    c.add_argument("--len", type=int, default=48)
    c.set_defaults(func=cmd_check)

    r = sub.add_parser("run", help="send and verify against the UART0 log")
    r.add_argument("--tx", required=True, help="port wired to the SC16 channel")
    r.add_argument("--log", required=True, help="NRC7394 UART0 console port")
    r.add_argument("--ch", choices="AB", default="A")
    r.add_argument("--baud", type=int, default=115200, help="SC16 channel baud")
    r.add_argument("--log-baud", type=int, default=115200)
    r.add_argument("--lines", type=int, default=100)
    r.add_argument("--len", type=int, default=48, help="line length (<= 63)")
    r.add_argument("--burst", type=int, default=1, help="lines per write")
    r.add_argument("--gap-ms", type=int, default=300, help="pause between writes")
    r.set_defaults(func=cmd_run)

    a = p.parse_args()
    if a.len > 63 or a.len < 10:
        p.error("--len must be 10..63")
    a.func(a)


if __name__ == "__main__":
    main()

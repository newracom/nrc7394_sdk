# sample_sc16is750 test

Goal: prove that the application can talk to an SC16IS752 over I2C through
`lib/sc16is750` and that every byte sent into channel A and B reaches the
application, in order and unchanged, without starving other tasks.

Files in this folder:

| File | Purpose |
|---|---|
| `sc16_rx_pattern.py` | generates patterns, checks a saved log, or sends and checks automatically |
| `pattern_A.txt`, `pattern_B.txt` | 100 lines each for channel A / B, for sending from a terminal |

Each pattern line is 48 characters plus CRLF:

```
A0001:"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGH:4F
```

`A0001` is channel and sequence number, the body is printable ASCII shifted by
one per line, and `4F` is the sum of the preceding characters (mod 256) in hex.
A missing line shows up as a missing sequence number, a damaged one as a
checksum mismatch.

## Setup

1. Wire the SC16IS752 as in [../README.md](../README.md) (I2C: SCL GP7,
   SDA GP6, A0 = A1 = GND, pull-ups, 1.8432 MHz crystal).
2. Connect a USB-UART to TXA/RXA (and a second one to TXB/RXB for channel B),
   115200 8N1, TX/RX crossed. Every USB-UART GND to the NRC7394 board GND.
3. UART0 (NRC7394 console, GP8/GP9) on a third USB-UART.
4. Python 3 on the PC. `run` also needs `pip install pyserial`; `gen` and
   `check` do not.

## Build

```
sdk/apps/sample_uart_bridge/test/build_sc16_test.sh sc16is750
```

Plain build (no `sc16con`): the sample drives the chip and the CLI stays on
UART0. The script removes the output directory first, builds and prints the
image to flash. By hand:

```
make select target=nrc7394.standalone APP_NAME=sample_sc16is750
make
```

The build does not track `-D` flags: when switching between a plain and a
`sc16con` build of the same app, remove
`out/nrc7394/standalone_xip/sample_sc16is750` first (the script does).

## Tests

### T0 Boot

- Goal: the chip answers with the configured bus, pins and clock.
- Run: flash, reset, watch UART0.
- Expected:
  ```
  SC16IS75x I2C0: SCL GP7, SDA GP6, 100000 Hz (clock source 0), addr 0x4d
  SC16IS75x UART A/B: 115200 baud, 8N1, xtal 1843200 Hz
  I2CSetup is success
  device found
  SC16IS750_UART_TEST
  ```
  No `This baudrate (115200) is not support`, no `c_A=` / `c_B=` lines until
  something is sent.
- If it fails: `device not found` with a flood of `c_A=ÿ(0xff)` means no I2C
  answer (every register reads 0xFF): wiring, pull-ups, address straps,
  I2C/SPI select pin, power/GND.

### T1 Short line

- Goal: basic receive and line handling.
- Run: type `hello` and Enter on the channel A terminal.
- Expected on UART0: `c_A=h(0x68)` ... `c_A= (0x0d)`, `c_A= (0x0a)`,
  `[CH_A:hello]`. The sending terminal shows nothing: the sample does not
  echo (enable local echo if wanted).

### T2 100 lines on channel A

- Goal: no loss or corruption over a long input.
- Run (automatic; close terminals on the two ports first):
  ```
  python sc16_rx_pattern.py run --tx COM5 --log COM6 --ch A
  ```
  `--tx` is the USB-UART on the SC16 channel, `--log` is NRC7394 UART0.
- Expected (about 33 s):
  ```
  sending 100 lines, about 33s (Ctrl+C stops and reports)
    sent 10/100, received 9
    ...
  channel A: sent 100, ok 100, missing 0, corrupt 0
  ```
  `received` stays one line behind `sent`.
- Run (Tera Term instead):
  1. Window 1, UART0: File > Log..., e.g. `ch_a.log`.
  2. Window 2, SC16 channel A port: Setup > Serial port > Transmit delay
     `0 msec/char`, `300 msec/line`.
  3. Window 2: File > Send file..., `pattern_A.txt`, Binary off.
  4. Window 1: File > Log > Close, then
     `python sc16_rx_pattern.py check ch_a.log --ch A`.
     Without Python, check that `[CH_A:A0001:...]` to `[CH_A:A0100:...]` are
     all in the log.
- If it fails: `received` falling behind and joined lines in `corrupt` mean
  the input is faster than the sample reads (~300 B/s, see the README); raise
  `--gap-ms`. `received` stays 0: wrong `--log` port, a terminal still holds
  it, or `--tx` is on the other channel.

### T3 100 lines on channel B

- Goal: same as T2 on the second channel (SC16IS752 only). With an SC16IS750
  build with `SC16IS750_SINGLE=y`; the boot log then reads
  `SC16IS75x UART A: ...` and channel B is not polled, so skip T3.
- Run: `python sc16_rx_pattern.py run --tx <channel B port> --log COM6 --ch B`
  (or `pattern_B.txt` and `check ... --ch B`).
- Expected: `channel B: sent 100, ok 100, missing 0, corrupt 0`.

### T4 Other tasks keep running

- Goal: the polling loop does not starve lower-priority tasks.
- Run: while sending to channel A from a terminal, type `show version` and
  `show task` on UART0 (`run` holds the UART0 port, so use a terminal).
- Expected: both answer at once.
- Note: commands typed on an SC16 channel are only printed
  (`[CH_A:show version]`), not run; the CLI is on UART0 in this sample. Running
  commands from the SC16 channel is the SC16 console test
  (`sample_uart_bridge/test`).

### T5 SPI build

- Goal: the SPI variant still compiles and links.
- Run: in `sample_sc16is750.c` comment out `#define SC16IS750_I2C`, enable
  `#define SC16IS750_SPI`, build.
- Expected: build succeeds; the boot log prints
  `SC16IS75x SPI0: MISO GP12, MOSI GP13, CLK GP17, CS GP14, 400000 Hz, mode 0`.
  SPI hardware is covered by the SC16 console SPI test.

### T6 SC16 console build

- Goal: the sample does not fight the console for the chip.
- Run: `build_sc16_test.sh sc16 sample_sc16is750`, flash, watch the SC16
  channel A port (now the console).
- Expected: `sample_sc16is750: SC16IS75x is the console in this build, test skipped`,
  and the CLI works on the SC16 port.

## Troubleshooting

| Symptom | Cause |
|---|---|
| `device not found`, `c_A=ÿ(0xff)` flood | no I2C answer: wiring, pull-ups, address straps, I2C/SPI select, power/GND |
| Garbled characters | baud rate or crystal differs from 115200 / 1.8432 MHz |
| `received` stays 0 in `run` | wrong `--log` port, port held by a terminal, or `--tx` on the other channel |
| Lines run together, `corrupt` with joined lines | input faster than ~300 B/s; raise `--gap-ms` |
| First line `[CH_A:]` looks empty after connecting | 0xFF bytes read before the chip was connected filled the line buffer; the next line is fine |

## Result (fill in)

| Test | Date | Result |
|---|---|---|
| T0 |  |  |
| T1 |  |  |
| T2 |  |  |
| T3 |  |  |
| T4 |  |  |
| T5 |  |  |
| T6 |  |  |

# sample_sc16is750

Drives an SC16IS750/752 I2C/SPI-to-UART bridge from the application and prints
what arrives on its UART channels on the NRC7394 console (UART0).

- `SC16IS750_UART_TEST` (default): every byte received on channel A/B is
  printed as `c_A=x(0xNN)`, and every line (ended by LF) as `[CH_A:...]`.
- `SC16IS750_GPIO_TEST_ENABLE`: toggles SC16 GPIO `SC16IS750_GPIO_TEST_PIN`
  every second.

## Build

```
make select target=nrc7394.standalone APP_NAME=sample_sc16is750
make
```

Bus selection is in `sample_sc16is750.c`: `SC16IS750_I2C` (default) or
`SC16IS750_SPI`.

The default is an SC16IS752 (channels A and B). For an SC16IS750 (one UART)
build with `SC16IS750_SINGLE=y` (or enable `#define SC16IS750_SINGLE`): the
sample then sets up and polls channel A only. Polling channel B on an
SC16IS750 reads undefined registers.

```
make select target=nrc7394.standalone APP_NAME=sample_sc16is750 SC16IS750_SINGLE=y
```

Register map, FIFO, I2C addresses and pin functions of channel A are the same
on both chips; only the package pinout differs.

## Wiring

| SC16IS752 / SC16IS750 | I2C mode (default) | SPI mode |
|---|---|---|
| I2C/SPI select | VDD | GND |
| SCL/SCLK | GP7 (SCL) | GP17 (SCLK) |
| SDA | GP6 | not connected |
| A0/CS | GND | GP14 (CS) |
| A1/SI | GND | GP13 (MOSI) |
| SO | not connected | GP12 (MISO) |
| RESET (active low) | VDD or pull-up | VDD or pull-up |
| IRQ | not used | not used |
| VDD / VSS | 3.3 V / GND (common with the NRC7394 board) | same |
| TXA/RXA, TXB/RXB | test UARTs, 115200 8N1, TX/RX crossed | same |

- I2C address 0x4D needs A1 = A0 = GND (A1 = A0 = VDD is 0x48).
- SCL/SDA need pull-ups (2.2 to 4.7 kOhm to 3.3 V).

## Limitations

- **Crystal**: `lib/sc16is750` assumes a 1.8432 MHz crystal
  (`SC16IS750_CRYSTCAL_FREQ`), so 115200 is the highest baud rate.
- **Throughput**: about 300 B/s per channel. `sc16is750.c` waits 1 ms after
  every I2C access, the sample reads RHR one byte per access, and it prints
  ~13 console bytes per received byte. Faster input overruns the 64-byte RX
  FIFO; send at most one 48-character line every 300 ms.
- **Polling**: RX is polled (about every 1 ms); the IRQ pin is not used.
- **Receive only**: nothing is echoed back to the SC16 channel, so the sending
  terminal shows nothing unless local echo is on.
- **Line buffer**: 63 characters per channel; longer lines are cut.
- **No chip**: without the chip every register reads 0xFF, so the log shows
  `This baudrate (115200) is not support`, `device not found` and a stream of
  `c_A=ÿ(0xff)`.
- **SC16 console builds** (`sc16con` alias): the console owns the chip, so the
  sample prints a notice and does not run the test.

## Test

See [test/TEST.md](test/TEST.md).

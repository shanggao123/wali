# Wali mainboard v1 pin map

Baseline: `D:/work/wali/2.原理图/ESP32主板.pdf` (2026-09-20),
`D:/work/wali/1.传感器资料/YD-ESP32-S3资料/YD-ESP32-S3资料/YD-ESP32-S3-SCH-V1.4.pdf`,
and the user's photograph of the 1.3-inch display. The XiaoZhi checkout was
`5d54beb743ff49c4e8db81bbef9413bdd6e2ba17` when this file was created.

The controller is a complete YD-ESP32-S3 development board containing an
ESP32-S3-WROOM-1-N16R8, USB connectors and an onboard regulator, as confirmed
by the user. The intended power path is external 12 V -> buck converter ->
5 V -> development-board 5 V input. The display connector is wired to 5 V,
also confirmed by the user. The display module's allowed VCC range and the
exact power connector still need a physical or vendor-specification check.

| Function | ESP32-S3 GPIO | Mainboard net | Status |
| --- | --- | --- | --- |
| Motor A PWM / IN1 / IN2 | 4 / 5 / 6 | PWMA / AIN1 / AIN2 | From mainboard PDF; disabled for V0.1 |
| Motor B PWM / IN1 / IN2 | 7 / 15 / 16 | PWMB / BIN1 / BIN2 | From mainboard PDF; disabled for V0.1 |
| Motor standby | 17 in PDF; not connected to STBY on assembled board | STBY | STBY is tied directly to 5 V. Power-off continuity test found no connection between GPIO17 and STBY. Firmware leaves GPIO17 unused. Keep motor VM disconnected. |
| LU9685 I2C | 8 / 9 | SDA / SCL | Assembled bus ACKed only at address `0x00`. User measured 5 V on the module side with SDA/SCL disconnected and 4.1 V when connected to the mainboard. The module schematic pulls both lines to DVCC (5 V in the mainboard PDF). A bidirectional I2C level shifter is recommended for permanent use. |
| PCM5102 I2S output | 18 / 39 / 40 | BCK / LCK-LRCK / DIN | Manual tone and XiaoZhi popup playback passed; 48 kHz output-only codec |
| INMP441 I2S input | 41 / 42 / 2 | SCK / WS / SD | L/R tied to 3.3 V (right slot); 16 kHz capture and spoken conversation passed |
| Display SPI clock / data | 12 / 11 | SCL-SCK / SDA-MOSI | From mainboard PDF and display photo |
| Display reset / data-command / backlight | 14 / 13 / 21 | RST / DC / BLK | From mainboard PDF and display photo |
| Display CS | 10 in PDF | CS | **Mismatch:** photographed 7-pin display has no CS pin; software uses no CS. Trace GPIO10 before assigning it elsewhere. |
| Subboard UART TX / RX | 1 / 47 | M_TX / M_RX | Wired UART exchange, restart, four-image command and ACK passed; framed protocol v1 built, physical test pending |
| BOOT button | 0 | GPIO0 | Shown on YD development-board schematic; verify button is accessible after assembly |
| Native USB D- / D+ | 19 / 20 | USB | Shown on YD development-board schematic; verify which USB socket is routed/exposed |
| UART0 | U0TXD / U0RXD | TXD / RXD | YD development-board schematic; preferred for early serial logs if exposed |

## Display module

The photographed back label says `Driver IC: ST7789`, `Pixel: 240x240`,
`Interface: SPI`, `Size: 1.3 inch`. Its physical header, left to right as
printed on the photographed front, is `GND VCC SCL SDA RES DC BLK`.
`SCL` and `SDA` here are SPI clock and MOSI, not I2C. There is no CS header
pin. The exact VCC rating and panel offsets still require confirmation.
SPI mode 3, BGR order, zero offsets and active-high BLK produced a working
Wi-Fi configuration screen during bring-up.

Bench observation: the screen VCC measured 4.97 V, yet it stayed blank while
the diagnostic firmware reported SPI writes. With the test firmware holding
SCL, SDA, DC, and RES high, 3.3 V was measured at each screen-header pin.
A visually similar seven-pin module [schematic](https://www.icbanq.com/icdownload/V2_DATA/ICBShop/Board/ZJY111_1.3_7P%20IPS%20TFT%20LCD%20Module.pdf)
shows VCC connected directly to panel VDD and its three-pin component used
for backlight control. The photographed module's published 5 V rating remains
unverified. After isolating the 5 V feed and powering the display at 3.3 V,
the XiaoZhi Wi-Fi configuration UI became visible with SPI mode 3. The red
test initially appeared blue; switching to BGR order made it red. The user
later observed that the screen also displayed correctly when powered at 5 V.
This confirms short-term operation at both voltages, but not the module's
long-term voltage rating. The cause of the original blank screen cannot be
separated between supply voltage and SPI mode from these tests.

## Electrical checks before first power-on

- Confirm the buck output is 5 V before attaching the ESP32 board and confirm
  the board's local 3.3 V rail after attaching it. Do not apply 12 V to an
  ESP32 module or its 5 V header.
- Confirm that the photographed display module accepts the 5 V wired to its
  connector. The photo identifies the driver but does not state an input-
  voltage range. With the display disconnected from GPIO21, check whether
  the BLK pin is pulled above 3.3 V when its VCC is 5 V; do not connect a
  5 V signal directly to GPIO21.
- Confirm continuity from each display header pin to the named mainboard net.
  In particular, the 7-pin module has no CS pin even though the PDF labels
  GPIO10 as CS.
- TB6612 STBY is tied to 5 V, and a power-off continuity test found that it
  does not reach GPIO17. Keep motor VM disconnected during normal operation.
  An isolated, supervised bench probe is described in `motor-bench.md`; it is
  not acceptance of unattended motion. Before normal motor control, rewire
  STBY to default low during boot/reset and verify the
  voltage compatibility of every motor control input. The mainboard PDF shows
  TB6612 logic VCC at 5 V. The Toshiba TB6612FNG datasheet specifies VIH >=
  0.7 x VCC (3.5 V when VCC is 5 V), so ESP32's 3.3 V high is not guaranteed
  to register. Use a verified 3.3 V logic supply or suitable level shifting
  after reviewing the actual module wiring. Firmware cannot control the
  present fixed-high STBY net.
- Keep motor VM disconnected and servo horns/loads disconnected during V0.1.
  The PDF marks TB6612 logic VCC and LU9685 V+/DVCC as 5 V; their module
  requirements and available current remain to be checked before use.
- The LU9685 module reference schematic has 4.7 kOhm SDA/SCL pull-ups to DVCC.
  The user's actual open-circuit measurement was 5 V on both bus lines;
  reconnecting the ESP32 pulled them to 4.1 V. The ESP32-S3 pins are not 5 V
  tolerant. Leave SDA/SCL disconnected until a bidirectional level shifter or
  verified 3.3 V logic supply isolates GPIO8/9 from the 5 V pull-ups. See
  `servo-bench.md`.

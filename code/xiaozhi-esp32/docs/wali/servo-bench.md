# LU9685 / SG90 servo bench bring-up

The mainboard PDF assigns GPIO8 to SDA and GPIO9 to SCL. It connects the
LU9685 module's V+ and DVCC to 5 V. The supplied LU9685 module schematic has
4.7 kOhm pull-ups from both I2C lines to DVCC. On the assembled hardware, the
user measured 5 V on SDA/SCL with the mainboard disconnected and 4.1 V with
the ESP32 connected. These levels are unsafe for direct ESP32-S3 GPIO input.

## Electrical gate

1. Power off. Keep the existing SDA/SCL connection to GPIO8/9 open. Do not
   flash or run servo bench mode while the lines are connected directly.
2. Insert a **bidirectional I2C level shifter** in both SDA and SCL paths.
   Connect its low-voltage side to ESP32 GPIO8/GPIO9 and 3.3 V; connect its
   high-voltage side to the LU9685 SDA/SCL and 5 V. All grounds must be common.
   The existing direct SDA/SCL copper paths must be opened, or the shifter is
   bypassed. A resistor divider is not a bidirectional I2C interface.
3. Before reconnecting GPIO8/9, power the boards and measure the shifter's
   ESP32-side SDA and SCL to GND. Each idle line must be no more than 3.3 V.
4. Supply the SG90 servos from a 4.8-6 V rail with enough current headroom;
   do not feed nine servo motors through the ESP32 development-board 3.3 V
   rail. Connect just one unloaded servo for the first movement test. Remove
   its horn/linkage so moving to 90 degrees cannot hit a mechanical stop.

## Firmware

The normal board build has `WALI_ENABLE_SERVO_BENCH_TEST=0`. The separate web
controller probes the servo bus, but sends no angle until an explicit request.
`wali_servo_bench.h` contains the
isolated test driver. To make a bench image after the electrical gate passes,
set the bench flag to 1 and `WALI_ENABLE_SERVO_WEB` to 0 in `config.h`, and build
`wali-main-v1` with ESP-IDF v6.1. Double-click selects a connector while stopped;
long presses request reference, a two-degree return ramp, and stop. Triple-click
requests stop at any time. Use the web interface for ongoing calibration.
Keep a separate named copy of this image; return the flag to 0 and rebuild
the normal image afterward.

The first bench build probed 7-bit address `0x40` and received no ACK. A
read-only address scan on the assembled bus found one ACK, at `0x00`. The
supplied STM32 example also sends raw address byte `0x00` for its default
module, so the CH0 bench build now uses 7-bit address `0x00`. That address is
the I2C general-call address: verify that the LU9685 is the only device on
this bus before using the test. A failed ACK blocks motion commands. The
driver does not send the vendor reset command because resetting the module
could move other channels.

The previous single-command diagnostic used this sequence: each
BOOT hold sends exactly one CH0 command: 90 degrees, 91 degrees, 90 degrees,
then angle 200 to disable PWM. The next stage is logged and only advances on
ACK. Observe the servo after each hold to identify which command causes an
unexpectedly large movement. The 90-degree step can still reposition a servo
whose physical starting angle is unknown. Complete the fourth stage to stop
the PWM signal; if the servo stalls, buzzes continuously or gets hot, cut its
power instead. No other channel is commanded. The actual mechanical direction
and safe limits must be established on the unloaded servo before fitting the
horn. Repeat one channel at a time for the remaining eight SG90 servos,
updating the channel map as verified.

The original source material is the supplied `ESP32主板.pdf`, LU9685 module
schematic and protocol example under `1.传感器资料/Lu9685/驱动源码`. The ESP32-S3
has no 5 V tolerant GPIO according to Espressif's
[USB device hardware guidance](https://docs.espressif.com/projects/esp-idf/en/v5.0.1/esp32s3/api-reference/peripherals/usb_device.html).
TowerPro's [SG90 analog](https://towerpro.com.tw/product/sg90-analog/)
specification lists an external 4.8 V supply; check the actual servo variant
and label before finalizing the power budget.

## Observed on the assembled board

The bus ACKed only at `0x00`; `0x40` did not ACK. CH0 responded to every
diagnostic command. The first command to 90 degrees after PWM was disabled
caused a large, fast movement; its physical starting angle was not measured.
Moving from 90 to 91 degrees and back caused only small movements. Sending 200
to disable PWM caused no visible movement. This confirms basic CH0
communication and motion, but does not establish a safe startup angle or
explain the initial positioning movement for the other channels. The normal build keeps
the bench flag off; no servo command is sent on startup or BOOT long press.

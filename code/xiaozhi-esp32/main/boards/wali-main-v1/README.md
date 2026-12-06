# Wali mainboard v1 (V0.1)

Target: the complete YD-ESP32-S3 development board carrying an
ESP32-S3-WROOM-1-N16R8, wired through the Wali mainboard. The user's power
path is 12 V -> buck converter -> 5 V -> development-board 5 V input, and
the display connector is wired to 5 V. This is a unique XiaoZhi board identity,
selected with
`python scripts/build.py wali-main-v1 --name wali-main-v1 --wake-word disabled`
when the local ESP-IDF 6.1 environment is working.

For the assembled robot's custom phrase “你好瓦力”, build with
`python scripts/build.py wali-main-v1 --name wali-main-v1 --wake-word 'custom:ni hao wa li:你好瓦力'`.
Both the app and speech-model assets must be installed; see
[`docs/wali/wake-word.md`](../../../docs/wali/wake-word.md) for the two-step LAN procedure.

V0.1 initializes the 1.3-inch SPI ST7789 display and BOOT button. It holds
the TB6612 PWM and direction inputs low. The user reports STBY directly tied
to 5 V, so firmware no longer drives GPIO17. A power-off continuity test found
no connection between GPIO17 and STBY. Motor VM remains disconnected for
normal firmware operation. A separate supervised bench probe is documented
below; normal robot motion still requires a safe disabled state through
power-up and reset. Speaker output uses the PCM5102 codec. The user has now
soldered one INMP441 with L/R tied to 3.3 V; the firmware reads its I2S right
slot at 16 kHz on SCK=GPIO41, WS=GPIO42, SD=GPIO2. The user verified capture,
activation, and a stable spoken conversation after reset. Servo and MCP robot
tools are not initialized. UART1 uses GPIO1 TX and GPIO47 RX for the subboard.
The user confirmed the earlier PING/PONG and four-image command test after
restarts. The current build replaces those text commands with framed protocol
v1 from `../../../../wali-uart-protocol.md`, including CRC16, heartbeat,
sequence, ACK and recovery after either board restarts. It automatically maps
XiaoZhi idle/listening/connecting/speaking to IMAGE_07/08/09/10. The user
verified automatic state expressions and subboard-reset recovery on hardware.
The mainboard adds MCP tools
`self.wali.set_expression` (image IDs 7..10, 15-second override) and
`self.wali.get_expression_status` (online, desired and ACK-confirmed image).
The user verified voice control, confirmed image numbers, and automatic
expression switching after the 15-second override expires.

The earlier manual 1 kHz test passed on both speakers after the PAM8406 trim
controls were adjusted. The current firmware sends XiaoZhi playback through
I2S BCLK=GPIO18, LRCK=GPIO39, DIN=GPIO40 at 48 kHz stereo. Each decoded mono
sample is sent to both DAC channels. Output remains capped at the verified
30% level until the amplifier gain is calibrated. Ordinary network and
activation prompts use this output path. The user confirmed
that popup playback, automatic prompts, activation, and Wi-Fi reconnection
passed on the physical board; microphone recording and spoken interaction also
passed. The PAM8406 bridge speaker
negative terminal must go to its amplifier output, not to ground.

Normal single-click BOOT listening requires completed activation. Local bench
controls and periodic microphone peak logs are disabled by default with
`WALI_ENABLE_BENCH_DIAGNOSTICS=0` in `config.h`. Set it to `1` and rebuild the
mainboard firmware to enable double-click popup playback, triple-click six-second
microphone capture, and long-press image cycling for 15 seconds. Return the
switch to `0` for the ordinary build; this does not change voice MCP control.
The user flashed the diagnostics-off build and reported successful verification.

An isolated V0.3 continuous motor PWM test is available behind
`WALI_ENABLE_MOTOR_BENCH_TEST`, which is also disabled in the ordinary build.
Its separately compiled image and supervised procedure are documented in
`docs/wali/motor-bench.md`. The user reports two 12 V JGB37-520 motors and VM
wired to the PCB's 12 V rail. The user verified that both motors rotate with
the 20% test image and stop when 12 V is removed. Direction and software stop
remain to be tested.

The ordinary mainboard firmware now has a PIN-authorized LAN OTA trigger.
After a one-time USB bootstrap, a Windows PC on the same Wi-Fi can publish a
new mainboard application image with `scripts/wali_lan_ota.py`. See
`docs/wali/lan-ota.md` for the build, flash, update and rollback checks. The
motor bench image does not expose this trigger.
The board now also serves a browser upload page on port 8080. See
`docs/wali/web-ota.md`; the Windows script is still usable as a fallback.

The same server provides `/motor` for live A/B PWM values (both initially zero).
The browser refreshes its values every 200 ms; a 750 ms lease expiry, disconnect,
or upgrade clears output. See `docs/wali/motor-web-pwm.md`. No motor test starts at boot.

The same server provides `/servo` for nine-channel LU9685 calibration. It
supports explicit initial positioning, 1-degree ramps, limits and neutral-angle
configuration persisted in NVS, grouped moves, and stop requests. Opening the
page sends no angle. Each boot positions calibrated CH0..CH8 to their saved
neutral angles after a 1-second delay, then sweeps each saved minimum/maximum
at 50 ms per degree and returns to neutral. PWM remains enabled until stopped.
This includes right arm CH7 and left arm CH8; saved NVS settings take precedence.
See `docs/wali/servo-web.md`.

LU9685 single-channel servo bench code is behind
`WALI_ENABLE_SERVO_BENCH_TEST` in `config.h`. The normal firmware keeps it
disabled. On the assembled bus, only address `0x00` ACKed. The supplied module
schematic pulls SDA/SCL to DVCC, and the assembled bus measured 5 V
disconnected / 4.1 V connected to the ESP32. A bidirectional I2C level shifter
is recommended before permanent use. See `docs/wali/servo-bench.md`.

The display now starts directly into the XiaoZhi UI using SPI mode 3 at 4 MHz
and BGR color order. These settings produced the correct red test color and a
working Wi-Fi configuration screen. Default backlight brightness is 40%; a
previously saved user brightness remains respected. The temporary GPIO and
full-screen color tests have been removed.

The main screen uses compact rounded status badges for servo startup,
self-test channel, movement/holding/stopped state, and subboard heartbeat
connectivity. Initialization/communication faults have a separate red banner.
Holding BOOT for two seconds while idle opens a device information page with
the current IP, browser address, app version and short ELF SHA. It closes on
conversation/notification events or after 20 seconds. Light/dark themes are
supported. Chat subtitles and OTA PIN notifications keep their existing areas. See
`docs/wali/main-screen.md` for semantics and the hardware acceptance checklist.

The photographed screen has seven pins: `GND VCC SCL SDA RES DC BLK`; there
is no CS pin. The mainboard PDF nevertheless labels GPIO10 as CS. This board
driver therefore uses `GPIO_NUM_NC` for LCD CS. See `docs/wali/pinmap.md`
for the remaining electrical checks and provisional display settings.

Keep motor VM and servo loads disconnected for normal operation. Before normal
motor control, rewire STBY so it defaults low during reset and can be controlled
without any 5 V connection to an ESP32 GPIO. The mainboard PDF shows TB6612
logic VCC at 5 V; its specified high-level threshold is 0.7 x VCC, so 3.3 V
ESP32 outputs are not guaranteed high. Review the actual module wiring before
choosing a 3.3 V logic supply or level shifting. Verify display VCC and BLK
polarity before testing the screen.

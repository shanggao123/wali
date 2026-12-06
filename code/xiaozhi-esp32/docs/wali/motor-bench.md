# Wali V0.3 continuous motor PWM test

The user requested a simpler motor test: both TB6612 channels output PWM
continuously after the test firmware boots. There is no BOOT-button sequence.
The user identified two JGB37-520 motors marked 12 V, 200 rpm, 0.75 kg.cm;
motor VM is connected to the PCB's 12 V rail. The external source's current
limit and the installed motor vendor have not been confirmed. A manufacturer's
matching motor variant lists 0.2 A rated and 1.2 A stall current, but these
values are not measurements of the installed motors.

## Firmware behavior

- Normal firmware keeps `WALI_ENABLE_MOTOR_BENCH_TEST=0`, sets the six motor
  inputs low on startup and has no motor-control button or voice command.
- The separate test image has the switch set to `1`, channel mask `3` (A+B),
  and duty `20`. It first configures both PWM channels at zero, then sets
  AIN1 and BIN1 high and applies 20% PWM at 20 kHz to both motors. AIN2 and
  BIN2 remain low.
- PWM continues until the 12 V supply is removed, the MCU is powered off, or
  the normal firmware is flashed. BOOT does not stop the motors. Motor
  direction depends on how each motor is wired to its output terminals.

The test image is
`D:/work/wali/build/wali-main-v1-motor-continuous-ab-20pct.bin` (SHA-256
`3735643585ff4988ab730f1ca38c228477dd98ad60f583ba1375e67d1be6258e`).
The repository's `build/xiaozhi.bin` was rebuilt with motor test disabled.
Flashing `@flash_args` from that build directory installs the normal image,
not this motor test.

## Flash and observation

**Switch off the external 12 V source before flashing.** With the serial
monitor closed, use this PowerShell command if the mainboard is still COM4:

```powershell
& 'D:\software\espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe' -m esptool --chip esp32s3 -p COM4 -b 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-freq 80m --flash-size 16MB 0x20000 'D:\work\wali\build\wali-main-v1-motor-continuous-ab-20pct.bin'
```

After flashing, the ESP32 may boot from USB. The motor PWM signal is already
active, even if VM is still unpowered. Raise both wheels clear of the bench
and arrange a reachable 12 V cutoff before restoring motor power. Both wheels
may start as soon as the 12 V rail comes on. Observe only briefly. Switch off
12 V promptly if a wheel is blocked, the board heats, the supply sags or the
motion is unexpected. Record which wheels turned and their directions.

The expected boot log is `MOTOR BENCH firmware: continuous PWM after boot`
and `Continuous PWM active: mask=3 duty=20% at 20 kHz`. These logs confirm the
software configured LEDC; they do not prove the physical waveform. A typical
multimeter cannot resolve 20 kHz PWM directly, although its DC reading may
show an average voltage.

After the test, restore the ordinary app image from
`D:/work/wali/code/xiaozhi-esp32/build` with `write-flash '@flash_app_args'`
using the same Python/esptool executable and serial-port options.

## Electrical limits

On the assembled board, TB6612 STBY is tied to 5 V and does not reach GPIO17.
The mainboard schematic shows TB6612 logic VCC at 5 V. The chip specifies
control input VIH of at least 0.7 x VCC, or 3.5 V at VCC=5 V; ESP32's 3.3 V
outputs therefore are not guaranteed to be recognized. This firmware cannot
provide a hardware emergency stop. A silent result is not evidence that the
PWM pins or motor wiring are wrong, and continuous operation is not a safe
final motion-control design.

## Observed result

The user reports that both motors rotate continuously with the 20% PWM test
image, and both stop immediately when 12 V is removed. The report does not yet
establish each wheel's rotation direction, PWM measurements, firmware-commanded
stop, reset behavior or driver temperature. The user will determine left/right
orientation and correct direction during installation.

References: [Toshiba TB6612FNG datasheet](https://toshiba.semicon-storage.com/info/TB6612FNG_datasheet_en_20141001.pdf?did=10660&prodName=TB6612FNG),
[NFP JGB37-520 variant data](https://precisionminidrives.com/product/37mm-diameter-miniature-dc-gear-motor-nfp-jgb37-520-dc-6v-12v-24v).

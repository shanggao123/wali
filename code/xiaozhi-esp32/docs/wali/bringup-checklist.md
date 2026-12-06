# Wali mainboard V0.1 bring-up checklist

## Before connecting power

- [ ] Record the exact YD development-board PCB revision. The user confirmed
      a complete YD development board; verify by continuity that 5 V enters
      its 5 V input and its onboard regulator feeds the module at 3.3 V.
- [ ] Measure the buck converter output with the ESP32 disconnected. Record
      output voltage, polarity and the supply current limit.
- [ ] Check 5 V-to-GND and 3.3 V-to-GND for shorts with power off.
- [ ] Check the display connector pin order against the actual 7-pin screen:
      `GND VCC SCL SDA RES DC BLK`. The user confirmed the connector is wired
      to 5 V; verify that this particular display module accepts 5 V. Check
      BLK voltage with GPIO21 disconnected; it must not drive 5 V into GPIO21.
- [ ] Disconnect motor VM, motors and servo loads. The assembled STBY is
      tied to 5 V. A power-off continuity test confirmed GPIO17 is not
      connected to STBY. Before any motor power test, rewire STBY to default
      low and resolve the TB6612 5 V logic versus ESP32 3.3 V signal levels.
- [ ] Identify the USB connector or UART adapter used for flashing and logs.
      Do not connect external 12 V and USB power simultaneously until the
      development-board power-path arrangement has been checked.

## Software and power-on

- [ ] Record the XiaoZhi commit and verify `idf.py --version` reports ESP-IDF
      6.1 before building.
- [ ] Build `wali-main-v1`; confirm the selected target is `esp32s3`, flash
      capacity is 16 MB, and the firmware board identity is unique.
- [ ] Flash over the verified port and capture the full boot log. Confirm
      both motor PWM pins and direction inputs remain low. Do not connect VM
      while STBY is tied to 5 V.
- [x] Verify the ST7789 shows XiaoZhi's startup/network state. If the panel
      is blank, check VCC and BLK first, then SPI mode, reset, wiring and panel
      offsets. Change one setting at a time and record the result.
- [ ] Perform three cold boots and three resets; record boot-log errors,
      display result, 5 V/3.3 V levels and any abnormal heating.

## Observed results

- 2026-09-27: The user reports that the current board boots and resets
  stably, and previously confirmed the Wi-Fi configuration screen displays
  normally. The exact reboot count, supply readings during those cycles,
  boot-log capture, and temperature observations have not been recorded here.
- The user chose to proceed with the current 3.3 V ESP32 control outputs and
  defer any TB6612 input-level changes. Motor power was outside this V0.1
  display/logic-board test.

The display/logic-board baseline did not exercise ordinary XiaoZhi audio.
Motor, servo and subboard drivers are not started.

## Speaker-only test (V0.2 preparation)

- [ ] With power off, confirm the PCM5102 DAC and PAM8406 amplifier are fitted,
      supplied at their intended voltages, and share ground with the ESP32.
      Confirm the DAC analog output reaches the amplifier input and the speaker
      is connected across one amplifier output pair (not to ground).
- [ ] Keep motor VM and servo power disconnected. Begin with amplifier volume
      low; the microphone can remain uninstalled.
- [x] Flash the speaker-test build, then press the YD development board's
      BOOT button twice within 500 ms. Expect a quiet 1 kHz tone for 0.5 s and
      the log `BOOT double-click detected`, followed by
      messages `Speaker test: 1 kHz at low level for 0.5 s` and
      `Speaker test finished`. Repeat once after a reset.
- [ ] If silent, check DAC/amp supply and ground, PCM5102 SCK/MCLK strap,
      PAM8406 mute/enable state, the three I2S wires (GPIO18/39/40), and
      amplifier input/output wiring. Record the actual module labels and
      results before enabling ordinary XiaoZhi speech playback.

Observed: BOOT double-click was recognized and the 0.5 s I2S write completed.
The user initially reported no sound, then heard only the right speaker. A
photo showed the PAM8406 module plugged directly into the mainboard with two
adjustable trimmers. After adjusting them, the user confirmed that both
speakers play the test tone. This verifies the local test-tone playback path;
the subsequent output-only XiaoZhi playback build was also tested below.

## XiaoZhi playback test (microphone absent)

- [x] Flash the output-only codec build and exercise the popup sound.
- [ ] Capture boot log `PCM5102 output ready at 48 kHz; microphone disabled`
      and record the display result from the same boot.
- [x] After the UI is ready, double-click BOOT within 500 ms. Confirm the
      built-in popup sound plays from both speakers at a comfortable level.
      This uses XiaoZhi's normal decode and playback path, unlike the earlier
      direct 1 kHz test.
- [x] Repeat after reset; confirm there is no I2S error, reboot, or sustained
      amplifier heating. Keep motor VM and servo power disconnected.
- [x] Record whether network/activation prompts also play normally. The
      microphone is not installed, so listening and voice recognition are not
      acceptance criteria for this phase.

Observed: the user confirmed that the built-in XiaoZhi popup playback test
succeeded, then reported that the reset and automatic prompt checks passed.
The exact boot log has not been supplied for archival review.

## Network and activation check

- [x] Confirm the display and startup prompt remain normal after a reboot.
- [x] Confirm Wi-Fi connection, activation, and a ready/idle screen.
- [x] Reboot once and confirm automatic Wi-Fi reconnection and the expected
      startup/activation prompt through both speakers. Microphone recognition
      is outside this check.
- [ ] Archive a full boot log, including protocol connection details and any
      OTA, MQTT, WebSocket, or TLS errors.

Observed: the user reports all network, activation, automatic prompt, and
reconnect checks passed. The raw serial log and exact Wi-Fi provisioning path
were not provided, so the protocol trace has not been independently reviewed.

## INMP441 right-channel capture test

- [x] User soldered one INMP441 with L/R connected to 3.3 V, selecting the I2S
      right slot. Mainboard nets are SCK=GPIO41, WS=GPIO42, SD=GPIO2.
- [x] Flash the microphone-enabled build. The serial log should report
      `INMP441 16 kHz right-slot input ready` without I2S initialization errors.
- [x] Triple-click BOOT within 500 ms per click to start a six-second local
      microphone diagnostic, even if activation is incomplete. Watch the serial
      log's `Microphone test: frames=... peak=... mean_abs=...` once per second.
      Frames should be nonzero; peak and mean_abs should rise with speech.
- [x] Now that the user reports successful activation, click BOOT once to start
      normal listening. Watch the
      `INMP441 right-slot peak` log at two-second intervals while speaking.
- [x] Confirm the assistant responds to spoken input. The user reports a
      successful conversation after activation.
- [x] Repeat a full conversation after reset. The user reports that it remains
      stable. Keep motor VM and servo power disconnected.

Observed: the user supplied serial output with `BOOT triple-click detected`,
`Microphone diagnostic started`, approximately 16,000 right-slot frames per
second, and nonzero peaks (18,364 to 32,768). A second six-second capture also
showed repeated 32,768 peaks even with speaker output later disabled. This
verifies I2S capture and nonzero data. The initial >>12 conversion amplified
the captured data by 16 relative to direct 32-to-16-bit conversion, so the
board codec now shifts by 16 and reports mean absolute amplitude.

With the corrected conversion, both six-second local diagnostics received
approximately 16,000 frames per second. The reported quiet run settled near
mean_abs=196-293; the speech run rose to about 421-1064. Brief first-second
peaks near 20,000 did not persist. Local capture and response to speech passed.
The user subsequently reported successful device activation, a successful
spoken conversation, and stable voice operation after reset. The speaker path
was verified earlier on both channels.

## Subboard UART continuity and PING/PONG test

- [x] User reports that the subboard cable is connected. Mainboard U7 is
      `1=5V, 2=GND, 3=M_TX(GPIO1), 4=M_RX(GPIO47)` per the mainboard guide.
- [x] Build the board-specific mainboard UART1 probe and the separate
      `esp32cam_round_lcd_test` responder with ESP-IDF 6.1. The responder keeps
      the existing dual-eye image loop.
- [ ] With power off, check end-to-end continuity and direction: mainboard
      GPIO1/TX reaches subboard RX, and mainboard GPIO47/RX reaches subboard
      TX. Subboard GPIO44/RX and GPIO43/TX are inferred from the camera-module
      header schematic and remain unconfirmed on the assembled board. Check
      that the common ground and 5 V supply are correctly placed.
- [x] Flash both builds. The user captured consecutive mainboard replies
      `PONG seq=299` through `PONG seq=317`, one per second, with no missing
      sequence in that excerpt. This verifies the wired two-way UART exchange
      under the current power and boot state. The reported `rtt=0 ms` means
      the response arrived within the timestamp resolution of this probe.
- [x] The user reports that communication returns normally after a restart.
      The exact reset sequence and post-restart serial excerpt were not
      archived, so separate-board reset and simultaneous cold-start behavior
      remain to be documented if they become relevant to a fault.
- [ ] Verify offline detection and reconnection by a controlled UART-data-only
      interruption. Do not unplug the powered 4-wire connector just to test
      this, because it also carries 5 V and ground.

The ASCII `WALI1 PING/PONG` exchange is a temporary electrical/link test, not
the framed application protocol described in the development guide. It does
not command the displays, camera, motors, or servos.

## Dual-eye expression command test

- [x] Build the mainboard and subboard expression-test firmware with ESP-IDF
      6.1. Both builds passed and the user tested the images on the assembled
      boards.
- [x] The user flashed the new expression-test images and reports that the
      subboard screens switch in response to the mainboard command. A fresh
      PING/PONG excerpt from this build was not supplied.
- [x] Hold the mainboard BOOT button for about two seconds after startup.
      Each hold requests the next fixed image: `IMAGE_07`, `IMAGE_08`,
      `IMAGE_09`, `IMAGE_10`, then back to `IMAGE_07`. The subboard should stop
      cycling and display the requested pair until another command or reset.
      The user reports the full expression test passed, including the requested
      four-step order and visual switching.
- [x] Mainboard log should show `BOOT long press: select IMAGE_07`, an `Eye
      IMAGE_07 request` and `Eye IMAGE_07 accepted by subboard`. The ACK means
      the subboard accepted the command into its display queue; visual
      inspection confirms the LCD update. A missing ACK retries twice, then
      reports `ACK timeout`. The user reports the linked ACK and XiaoZhi voice
      regression checks passed; the raw logs were not archived here.

This is still an ASCII bench protocol. Expression selection is not persisted
across subboard reset, and it is not yet coupled to XiaoZhi conversation state.
Motor and servo drivers remain disabled.

## Framed UART and automatic expressions (next build)

- [x] Both ESP-IDF 6.1 builds pass with shared `code/wali_uart_protocol.h`.
      A host-side protocol check covers valid frames, corrupted CRC, invalid
      length, version rejection and parser recovery.
- [x] The user reports that eye expressions now differ by XiaoZhi state on
      the assembled boards, consistent with flashing both framed-protocol
      images. A fresh binary-protocol UART log was not supplied.
- [x] Automatic expression switching is visible during state changes. The
      configured mapping is idle=IMAGE_07, listening=IMAGE_08,
      connecting=IMAGE_09, and speaking=IMAGE_10. The user reports that the
      subsequent online and EYE_SET ACK checks also passed; raw serial output
      was not archived.
- [ ] Long-press BOOT to select the next image for 15 seconds, then confirm
      the automatic state image returns.
- [x] The user reports ordinary spoken conversation still works with this
      framed-protocol build. A fresh audio log and separate left/right speaker
      check were not supplied for this build.
- [x] Reset the subboard while the mainboard remains powered; the heartbeat
      should report a new subboard session and resend the current image.
      The user reports this recovery test and its online/ACK log checks
      passed. A mainboard-only reset has not been separately reported. Avoid
      unplugging the powered 4-wire connector, which also carries 5 V and ground.

The framed firmware has been compiled and protocol-tested on the host. The
user reports visible state-dependent expressions, online/ACK checks, recovery
after a subboard-only reset, and successful conversation on hardware. Raw logs
and a separate speaker-channel check for this build have not been supplied.

## Voice-requested expressions through MCP

- [x] The board registers `self.wali.set_expression` with integer `image_id`
      constrained to 7..10, and `self.wali.get_expression_status`. The mainboard
      build passes with ESP-IDF 6.1. The subboard binary and UART frame format
      are unchanged.
- [x] Flash the **mainboard only** image. Voice invocation of the expression
      tool confirms this build is running on the board.
- [x] A spoken expression request invoked `self.wali.set_expression` and
      produced `MCP set_expression queued`, `MCP expression`, and a matching
      `EYE_SET ... ACK` for both IMAGE_07 and IMAGE_08. The transcript was
      “把眼睛切换到78号表情”, so the assistant invoked the tool twice, first 7
      then 8; IMAGE_08 was the final confirmed image. This confirms voice-to-
      MCP-to-UART-to-ACK, but the speech recognition/argument interpretation
      was ambiguous. The user later confirmed the 15-second return to automatic
      switching.
- [x] The user confirmed that querying the current expression number works.
      An invalid number such as 11 has not been tested yet; the tool schema
      should reject it before any UART command is queued.

MCP callbacks run on XiaoZhi's main task, so the set tool reports **queued**
without blocking for a subboard ACK. The UART task processes the ACK and the
status tool exposes the last confirmed image. The explicit voice command has
15-second priority over automatic state mapping. Voice control, expression
number query and automatic return were physically verified by the user.

## Mainboard bench diagnostic cleanup

The mainboard-only cleanup build disables BOOT double-click popup, triple-click
microphone capture, long-press manual image cycling, and periodic microphone
peak logs by default via `WALI_ENABLE_BENCH_DIAGNOSTICS=0`. BOOT single-click,
audio playback/capture, display, UART and MCP tools remain enabled. The 30%
speaker volume cap stays in place. Both switch settings compiled with ESP-IDF
6.1; the final generated image has diagnostics disabled. The user reports that
this image was flashed and verified on the assembled mainboard. Individual
regression logs were not archived. The subboard firmware is unchanged.

## V0.3 motor bench preparation

- [x] User identified two JGB37-520 motors marked 12 V, 200 rpm, 0.75 kg.cm.
      VM is wired to the PCB's 12 V rail. The external source and its cutoff
      arrangement have not been confirmed.
- [x] At the user's request, a separate mainboard-only image was compiled to
      output continuous 20% PWM at 20 kHz to both A and B channels after boot,
      with AIN1/BIN1 high. It needs no BOOT presses. The old pulse image was
      removed. The test image is saved outside the XiaoZhi build directory;
      the final `build/xiaozhi.bin` and `config.h` keep motor test disabled.
- [x] The user reports that both motors rotate continuously with the 20% PWM
      test image and stop immediately when 12 V power is removed. This confirms
      basic A/B output and power-cut stopping on the assembled board.
- [ ] Record each wheel's physical rotation direction and check reverse
      commands, firmware-commanded stop, reset behavior, source voltage and
      driver temperature. Duty/frequency were configured in firmware but not
      measured with an oscilloscope or logic analyzer. The user will determine
      left/right wheel orientation and correct direction during installation.

See `motor-bench.md` for the exact image and hardware limits. No motor has been
run or observed by the assistant.

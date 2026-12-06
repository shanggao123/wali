# Wali mainboard LAN OTA (Windows PC)

The normal `wali-main-v1` firmware exposes an OTA trigger on TCP port 8080 after
Wi-Fi connects. A Windows PC on the same LAN serves one application binary.
The main screen shows a six-digit, single-use authorization code for 120 seconds.
The existing XiaoZhi OTA writer downloads the file, writes the inactive app slot,
and restarts. This does not change the XiaoZhi activation/OTA service URL. The
motor bench firmware intentionally has no LAN OTA trigger.

## First installation over USB

1. Disconnect the motor 12 V/VM supply before restarting or flashing. In
   particular, do not run an OTA attempt while the continuous PWM bench image
   and motor power are both active. Use stable power for the ESP32 and PC.
2. In the ESP-IDF 6.1 terminal, build the ordinary `wali-main-v1` variant with
   `WALI_ENABLE_MOTOR_BENCH_TEST=0` in `main/boards/wali-main-v1/config.h`:

   ```powershell
   Set-Location 'D:\work\wali\code\xiaozhi-esp32'
   python scripts/build.py wali-main-v1 --name wali-main-v1 --wake-word disabled
   ```

   The OTA bootstrap app has also been saved as
   `D:\work\wali\build\wali-main-v1-lan-ota-bootstrap.bin` (SHA-256
   `6D7F964DAC68BBC6EEC5EE7EDBDCE22C0D6FDE778F20F79618FE237BEE0C037A`).
   The current `build\flash_args` points at this same app image; rebuild only
   if you change the source first.

3. With the mainboard on its USB port (previously COM4), flash the new build:

   ```powershell
   Set-Location 'D:\work\wali\code\xiaozhi-esp32\build'
   & 'D:\software\espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe' -m esptool --chip esp32s3 -p COM4 -b 460800 --before default-reset --after hard-reset write-flash '@flash_args'
   ```

4. Confirm normal UI and conversation. The serial log should say
   `WaliLanOta: LAN OTA page: http://<MAINBOARD-IP>:8080/` on the web-capable
   firmware; the earlier firmware logs the `/wali/ota/status` URL.
   From Windows,
   `Invoke-RestMethod http://<MAINBOARD-IP>:8080/wali/ota/status` should return
   `board`, `version`, `sha`, and `partition`. This is the bootstrap installation;
   later app updates use the LAN path.

## Updating from the Windows PC

Build a **new** ordinary `wali-main-v1` image, then run:

```powershell
Set-Location 'D:\work\wali\code\xiaozhi-esp32'
& 'D:\software\espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe' scripts\wali_lan_ota.py --device-ip <MAINBOARD-IP> --bin build\xiaozhi.bin
```

The script checks the board identity and image marker, starts a temporary HTTP
server on the Windows Wi-Fi address and port 8765, asks the board to show an OTA
PIN, and then prompts for that PIN. Keep the terminal open until it reports the
new `ota_0`/`ota_1` partition with `ota_state=valid`. If Windows has multiple network interfaces, pass
`--host-ip <WINDOWS-WIFI-IP>`. If Windows Defender Firewall asks, allow Python
on **private networks**; the ESP32 must reach TCP port 8765 on the PC. Keep the
PC and mainboard powered throughout the download and reboot.

The PIN is shown in the main screen's message area and the serial log line
`WaliLanOta: LAN OTA PIN: 123456`. If the top notification disappears when a
normal status update arrives, read the message area or an already-open serial
monitor. Use `esp_idf_monitor --no-reset` when connecting a monitor during an
active PIN request; a reset invalidates the current request.

Check the display, speaker, microphone, subboard link and spoken conversation
after the reboot. A changed OTA partition confirms the new image booted; normal
functional checks are still needed before mounting everything inside the body.
The bootloader's configured rollback helps if the new app crashes before
validation. It cannot repair an image that boots and later behaves incorrectly,
so retain USB access until the first LAN update and reboot tests pass.

This route updates **only the mainboard application image**. It does not update
the subboard program, assets partition, bootloader, or partition table. Those
must be serviced separately via USB when changed. The PIN is shown on the
main screen and local serial log; the HTTP server is intended for a trusted private LAN.

If the script cannot connect to port 8080, verify that the first USB flash used
the newly built normal firmware and that both devices are on the same reachable
LAN. If download fails, check the firewall and `--host-ip`; the script's local
server must stay running until the board finishes reading `firmware.bin`.

## Hardware validation, 2026-09-27

The user ran the Windows script against mainboard `192.168.31.32`. The PC
served `firmware.bin` over HTTP, the mainboard downloaded it, and the running
partition changed from `ota_0` to `ota_1` with `ota_state=valid`. Both reported
app SHA prefixes were `b3055946c10db3d4` because this first OTA exercise used
the same application image. The user then confirmed normal screen, audio
conversation, and subboard communication after the OTA reboot. A later update
with a changed application image has not yet been exercised.

For a browser-based flow after the one-time transition, see
`docs/wali/web-ota.md`.

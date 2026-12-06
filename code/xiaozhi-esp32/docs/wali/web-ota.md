# Wali mainboard browser OTA

The mainboard serves an upgrade page at `http://<MAINBOARD-IP>:8080/` after
connecting to Wi-Fi. On that page, choose a `wali-main-v1` application `.bin`,
request the six-digit PIN shown on the main screen, enter it, and click
**上传并升级**. The browser uploads the file directly to the mainboard. The board
writes the inactive OTA app partition, validates the image and board marker,
reboots, and reports `ota_state=valid` after its normal startup check.

## One-time transition from the earlier LAN OTA firmware

The earlier firmware at `192.168.31.32` already supports the Windows script
but does not serve a web page. Install the web-capable image once with that
working script:

```powershell
Set-Location 'D:\work\wali\code\xiaozhi-esp32'
& 'D:\software\espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe' scripts\wali_lan_ota.py --device-ip 192.168.31.32 --bin 'D:\work\wali\build\wali-main-v1-web-ota.bin'
```

The prepared image is 2,702,608 bytes with SHA-256
`391F5E468548C249BC4F5898ADC5B520600BE34E77E35A1DA329CC7D1349B935`.
If the router assigns a new IP, use the current mainboard IP instead. After
the script reports that the alternate partition is valid, open
`http://<MAINBOARD-IP>:8080/` in a browser on the same LAN.

## Later updates

1. Build the ordinary `wali-main-v1` firmware with
   `WALI_ENABLE_MOTOR_BENCH_TEST=0`. The application image is
   `D:\work\wali\code\xiaozhi-esp32\build\xiaozhi.bin`.
2. Open the mainboard web page. Select this `.bin`, click **获取验证码** and read
   the PIN from the main screen or local serial log.
3. Enter the PIN and click **上传并升级**. Leave the page open until it reports
   the new partition as valid. Check the display, conversation and subboard
   link after reboot.

The page updates only the **mainboard application**; it does not flash the
subboard, assets, bootloader or partition table. The existing Windows script
remains available if the browser cannot complete an upload. Both paths use the
same two app partitions and configured bootloader rollback. The PIN is
single-use and valid for two minutes. Use the page on a trusted private LAN.

The browser upload handler and page have passed local firmware compilation and
JavaScript syntax checks. Physical browser upload and reboot still need to be
verified on the mainboard.

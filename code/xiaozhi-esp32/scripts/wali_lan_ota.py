#!/usr/bin/env python3
"""Serve one Wali mainboard app image and request a PIN-authorized LAN OTA."""

import argparse
import http.server
import hashlib
import json
import socket
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path


MAX_APP_BYTES = 0x3F0000


def image_elf_sha(image_data: bytes) -> str:
    # ESP32-S3 image: 24-byte header, 8-byte segment header, esp_app_desc_t.
    # IDF v6.1 esp_app_desc_t places app_elf_sha256 at descriptor offset 144.
    if len(image_data) < 288 or image_data[32:36] != bytes.fromhex("3254cdab"):
        raise ValueError("expected ESP-IDF app descriptor in first image segment")
    return image_data[176:208].hex()[:16]


class FirmwareServer(http.server.ThreadingHTTPServer):
    allow_reuse_address = False
    allow_reuse_port = False

    def server_bind(self):
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        super().server_bind()


def request_json(url: str, payload=None, timeout=5):
    data = None if payload is None else json.dumps(payload).encode("utf-8")
    request = urllib.request.Request(
        url, data=data, headers={"Content-Type": "application/json"} if data else {}
    )
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.load(response)


def local_ip_for(device_ip: str) -> str:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.connect((device_ip, 8080))
        return sock.getsockname()[0]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device-ip", required=True, help="mainboard Wi-Fi IPv4 address")
    parser.add_argument("--bin", required=True, type=Path, help="wali-main-v1 xiaozhi.bin")
    parser.add_argument("--host-ip", help="Windows PC Wi-Fi IPv4 address (normally detected)")
    parser.add_argument("--port", type=int, default=8765, help="PC HTTP port (default: 8765)")
    args = parser.parse_args()

    image = args.bin.resolve(strict=True)
    size = image.stat().st_size
    with image.open("rb") as source:
        image_data = source.read()
    if (
        size < 1024
        or size > MAX_APP_BYTES
        or not image_data.startswith(b"\xe9")
        or b"WALI_MAIN_V1_OTA_IMAGE" not in image_data
    ):
        parser.error("expected a wali-main-v1 OTA-enabled app .bin within the 0x3f0000 slot")
    if not 1 <= args.port <= 65535:
        parser.error("port must be 1..65535")
    expected_sha = image_elf_sha(image_data)
    firmware_path = "/firmware-" + hashlib.sha256(image_data).hexdigest()[:12] + ".bin"
    host_ip = args.host_ip or local_ip_for(args.device_ip)
    base = f"http://{args.device_ip}:8080/wali/ota"
    before = request_json(base + "/status")
    if before.get("board") != "wali-main-v1" or before.get("image_marker") != "WALI_MAIN_V1_OTA_IMAGE":
        parser.error("device did not identify as wali-main-v1")
    if before.get("busy"):
        parser.error("device is already upgrading")
    print(f"Mainboard: {args.device_ip}, {before['partition']}, SHA {before['sha']}")
    print(f"Firmware: {image} ({size} bytes)")
    print(f"Expected firmware ELF SHA: {expected_sha}")

    class FirmwareHandler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != firmware_path:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            self.wfile.write(image_data)
            print("Mainboard downloaded firmware image.")

        def log_message(self, format, *values):
            print("HTTP: " + format % values)

    server = FirmwareServer((host_ip, args.port), FirmwareHandler)
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        print(f"PC firmware URL: http://{host_ip}:{args.port}{firmware_path}")
        request_json(base + "/prepare", {})
        pin = input("Enter the six-digit OTA PIN shown on the main screen: ").strip()
        if len(pin) != 6 or not pin.isdigit():
            parser.error("PIN must be six digits")
        request_json(
            base + "/start",
            {"pin": pin, "url": f"http://{host_ip}:{args.port}{firmware_path}"},
        )
        print("Upgrade accepted. Keep this window and power on until the board reboots.")
        deadline = time.monotonic() + 240
        while time.monotonic() < deadline:
            time.sleep(3)
            try:
                current = request_json(base + "/status", timeout=3)
            except (OSError, urllib.error.URLError, ValueError):
                continue  # The HTTP server vanishes briefly during restart.
            if current.get("partition") != before["partition"] and current.get("ota_state") == "valid":
                if current.get("sha") != expected_sha:
                    raise RuntimeError(f"board booted unexpected image: expected {expected_sha}, got {current.get('sha')}")
                print(
                    f"OTA booted and validated: {current['partition']}, SHA {current['sha']}. "
                    "Check screen, audio and conversation before assembling."
                )
                return
            if not current.get("busy") and current.get("sha") == before["sha"]:
                raise RuntimeError("upgrade did not switch slots; check mainboard serial log")
        raise TimeoutError("OTA status timed out; inspect the mainboard and serial log")
    finally:
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    main()

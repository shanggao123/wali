#!/usr/bin/env python3
"""Install mainboard wake-word assets over LAN after updating the application."""

import argparse
import hashlib
import http.server
import json
import struct
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

from wali_lan_ota import FirmwareServer, local_ip_for


def validate_assets(data):
    if not 12 <= len(data) <= 8 * 1024 * 1024:
        raise ValueError("expected an assets image within the 8 MiB partition")
    count, checksum, length = struct.unpack_from("<III", data)
    if length != len(data) - 12 or not count or count > length // 44:
        raise ValueError("invalid assets header or file table")
    if sum(data[12:]) & 0xFFFF != checksum:
        raise ValueError("assets checksum mismatch")
    files = {}
    start = 12 + count * 44
    for i in range(count):
        name, size, offset, _, _ = struct.unpack_from("<32sIIHH", data, 12 + i * 44)
        name = name.rstrip(b"\0").decode("utf-8")
        marker = start + offset
        begin = marker + 2
        if (begin > len(data) or size > len(data) - begin or name in files
                or data[marker:begin] != b"ZZ"):
            raise ValueError("invalid or duplicate assets file")
        files[name] = data[begin:begin + size]
    index = json.loads(files["index.json"])
    model = index.get("srmodels")
    custom = index.get("multinet_model", {})
    if not model or not files.get(model) or not custom.get("commands"):
        raise ValueError("missing speech model or custom wake-word commands")
    return checksum, index


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device-ip", required=True)
    parser.add_argument("--assets", required=True, type=Path)
    parser.add_argument("--host-ip")
    parser.add_argument("--port", type=int, default=18768)
    args = parser.parse_args()
    data = args.assets.read_bytes()
    checksum, index = validate_assets(data)
    host = args.host_ip or local_ip_for(args.device_ip)
    base = f"http://{args.device_ip}:8080"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def request(path, payload=None, pin=None):
        headers = {"Content-Type": "application/json"}
        if pin:
            headers["X-Wali-Pin"] = pin
        req = urllib.request.Request(base + path,
                                     None if payload is None else json.dumps(payload).encode(),
                                     headers)
        with opener.open(req, timeout=8) as response:
            return json.load(response)

    # Detect old firmware before requesting a PIN or causing a reboot.
    request("/wali/assets/status")
    served = threading.Event()
    path = "/wake-assets-" + hashlib.sha256(data).hexdigest()[:16] + ".bin"

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != path:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            self.wfile.flush()
            served.set()
            print("Mainboard downloaded wake-word assets.", flush=True)

    server = FirmwareServer((host, args.port), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        print("Resource commands:", json.dumps(index["multinet_model"], ensure_ascii=False))
        print(f"PC assets URL: http://{host}:{args.port}{path}", flush=True)
        request("/wali/ota/prepare", {})
        pin = input("Enter the six-digit OTA PIN shown on the main screen: ").strip()
        if len(pin) != 6 or not pin.isascii() or not pin.isdigit():
            raise ValueError("PIN must be six ASCII digits")
        request("/wali/assets/update", {"url": f"http://{host}:{args.port}{path}"}, pin)
        print("Accepted. Keep power and this server on until validation finishes.", flush=True)
        deadline = time.monotonic() + 240
        while time.monotonic() < deadline:
            time.sleep(3)
            if not served.is_set():
                continue
            try:
                status = request("/wali/assets/status")
            except (OSError, urllib.error.URLError, ValueError):
                continue
            if (status.get("assets_valid") and status.get("wake_running")
                    and status.get("assets_length") == len(data)
                    and status.get("assets_checksum") == checksum
                    and status.get("srmodels") == index["srmodels"]
                    and status.get("multinet_model") == index["multinet_model"]):
                print("Wake-word resources validated; detector is running. Test the spoken phrase.")
                return
        raise TimeoutError("resource validation timed out; retry after checking the main screen")
    finally:
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    main()

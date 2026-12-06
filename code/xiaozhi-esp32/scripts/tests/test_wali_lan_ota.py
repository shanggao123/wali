"""Prevent stale local download servers from producing false OTA success."""
from pathlib import Path
import contextlib
import importlib.util
import io
import tempfile
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location("wali_lan_ota", Path(__file__).resolve().parents[1] / "wali_lan_ota.py")
ota = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ota)


class LanOtaTests(unittest.TestCase):
    def image(self):
        data = bytearray(1024)
        data[0] = 0xe9
        data[32:36] = bytes.fromhex("3254cdab")
        data[176:208] = bytes(range(32))
        data[500:522] = b"WALI_MAIN_V1_OTA_IMAGE\0"
        return bytes(data)

    def test_descriptor_and_exclusive_listener(self):
        self.assertEqual(ota.image_elf_sha(self.image()), "0001020304050607")
        with self.assertRaises(ValueError):
            ota.image_elf_sha(bytes(1024))
        with ota.FirmwareServer(("127.0.0.1", 0), ota.http.server.BaseHTTPRequestHandler) as server:
            with self.assertRaises(OSError):
                ota.FirmwareServer(server.server_address, ota.http.server.BaseHTTPRequestHandler)

    def run_upgrade(self, sha):
        before = {"board": "wali-main-v1", "image_marker": "WALI_MAIN_V1_OTA_IMAGE",
                  "partition": "ota_0", "sha": "old", "busy": False}
        current = {"partition": "ota_1", "sha": sha, "ota_state": "valid"}
        with tempfile.TemporaryDirectory() as directory:
            image = Path(directory) / "test.bin"
            image.write_bytes(self.image())
            with mock.patch.object(ota, "request_json", side_effect=[before, {}, {}, current]) as request, \
                 mock.patch.object(ota, "FirmwareServer"), \
                 mock.patch("builtins.input", return_value="123456"), \
                 mock.patch.object(ota.time, "sleep"), \
                 mock.patch("sys.argv", ["ota", "--device-ip", "127.0.0.1", "--host-ip", "127.0.0.1", "--bin", str(image)]), \
                 contextlib.redirect_stdout(io.StringIO()):
                ota.main()
                url = request.call_args_list[2].args[1]["url"]
                self.assertRegex(url, r"/firmware-[0-9a-f]{12}\.bin$")

    def test_expected_image_succeeds(self):
        self.run_upgrade("0001020304050607")

    def test_wrong_valid_image_is_rejected(self):
        with self.assertRaisesRegex(RuntimeError, "unexpected image"):
            self.run_upgrade("different-image")

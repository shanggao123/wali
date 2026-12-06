import hashlib
import json
import os
import struct
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "app"))
storage = tempfile.TemporaryDirectory()
os.environ["WALI_ROOT"] = storage.name
os.environ["WALI_COOKIE_SECURE"] = "0"
from fastapi.testclient import TestClient
import main
from image import inspect_image


def image(board="wali-main-v1", version="2.5.1", marker=True):
    project = "xiaozhi" if board == "wali-main-v1" else "esp32cam_round_lcd_test"
    header = bytearray(24)
    header[0:2] = bytes([0xE9, 1])
    struct.pack_into("<H", header, 12, 9)
    header[23] = 1
    payload = bytearray(1024)
    struct.pack_into("<I", payload, 0, 0xABCD5432)
    payload[16:16 + len(version)] = version.encode()
    payload[48:48 + len(project)] = project.encode()
    payload[144:176] = b"\x12" * 32
    if marker:
        value = f"WALI_CLOUD_OTA_V1|{board}|1|".encode()
        payload[300:300 + len(value)] = value
    data = header + struct.pack("<II", 0x3C000020, len(payload)) + payload
    checksum = 0xEF
    for byte in payload:
        checksum ^= byte
    data.extend(bytes((len(data) | 15) - len(data)))
    data.append(checksum)
    data.extend(hashlib.sha256(data).digest())
    return bytes(data)


class CloudTest(unittest.TestCase):
    def setUp(self):
        main.init_db()
        with main.db() as c:
            for table in ("task_events", "tasks", "releases", "devices", "sessions", "login_limits", "admin"):
                c.execute("DELETE FROM " + table)
            c.execute("INSERT INTO admin VALUES(?,?)", ("test", main.password_hash("test-password-123")))
        self.client = TestClient(main.app)
        self.client.__enter__()
        r = self.client.post("/api/v1/admin/login", json={"username": "test", "password": "test-password-123"})
        self.csrf = {"X-CSRF-Token": r.json()["csrf"]}
        self.token = self.add("one")
        self.second = self.add("two")
        self.auth = {"Authorization": "Bearer " + self.token}
        self.auth2 = {"Authorization": "Bearer " + self.second}
        self.register("one", self.auth)
        self.register("two", self.auth2)

    def tearDown(self):
        self.client.__exit__(None, None, None)

    def add(self, id):
        r = self.client.post("/api/v1/admin/devices", headers=self.csrf,
                             json={"device_id": id, "name": id, "board": "wali-main-v1"})
        self.assertEqual(r.status_code, 200)
        return r.json()["token"]

    def register(self, id, auth):
        r = self.client.post("/api/v1/devices/register", headers=auth,
                             json={"device_id": id, "board": "wali-main-v1", "device_type": "mainboard",
                                   "firmware_version": "2.5.0", "elf_sha": "12" * 32})
        self.assertEqual(r.status_code, 200)

    def upload(self, version="2.5.1", board="wali-main-v1", data=None):
        r = self.client.post("/api/v1/admin/firmwares", headers=self.csrf,
                             data={"board": board, "notes": "test"}, files={"file": ("app.bin", data or image(board, version))})
        self.assertEqual(r.status_code, 200, r.text)
        return r.json()["id"]

    def create(self, release, **extra):
        return self.client.post("/api/v1/admin/ota/tasks", headers=self.csrf,
                                json={"device_id": "one", "release_id": release, **extra})

    def claim(self):
        return self.client.get("/api/v1/devices/one/ota/task", headers=self.auth).json()["task"]

    def report(self, task, phase, **extra):
        return self.client.post(f"/api/v1/devices/one/ota/tasks/{task}/status", headers=self.auth,
                                json={"phase": phase, **extra})

    def test_auth_and_csrf(self):
        outsider = TestClient(main.app)
        self.assertEqual(outsider.get("/api/v1/admin/devices").status_code, 401)
        self.assertEqual(self.client.post("/api/v1/admin/devices", json={"device_id": "bad", "board": "wali-main-v1", "name": "bad"}).status_code, 403)
        self.assertEqual(outsider.get("/api/v1/admin/devices", headers=self.auth).status_code, 401)
        self.assertEqual(self.client.get("/api/v1/devices/one/ota/task", headers=self.auth2).status_code, 403)
        self.assertEqual(self.client.get("/api/v1/devices/one/config").status_code, 401)

    def test_complete_targeted_upgrade_and_history(self):
        release = self.upload()
        task = self.create(release).json()["task_id"]
        self.assertEqual(self.client.get("/api/v1/devices/two/ota/task", headers=self.auth2).json(), {"task": None})
        self.assertEqual(self.claim()["task_id"], task)
        self.assertEqual(self.create(release).status_code, 409)
        self.assertEqual(self.report(task, "success").status_code, 409)
        for phase in ("downloading", "validating", "rebooting", "boot_check"):
            self.assertEqual(self.report(task, phase, percent=100 if phase != "downloading" else 0).status_code, 200)
        self.assertEqual(self.report(task, "success", elf_sha="ff" * 32, firmware_version="2.5.1").status_code, 409)
        self.assertEqual(self.report(task, "success", percent=100, elf_sha="12" * 32, firmware_version="2.5.1").status_code, 200)
        history = self.client.get("/api/v1/admin/ota/tasks/" + task).json()
        self.assertEqual(history["phase"], "success")
        self.assertEqual(len(history["events"]), 7)

    def test_download_requires_matching_active_task(self):
        release = self.upload()
        url = "/api/v1/ota/firmwares/" + release + "/download"
        self.assertEqual(self.client.get(url, headers=self.auth).status_code, 403)
        task = self.create(release).json()["task_id"]
        self.claim()
        self.report(task, "downloading")
        self.assertEqual(self.client.get(url, headers=self.auth2).status_code, 403)
        self.assertEqual(self.client.get(url, headers=self.auth).content, image())
        self.report(task, "failed", error="sha_mismatch")
        self.assertEqual(self.client.get(url, headers=self.auth).status_code, 403)

    def test_offline_expiry_cancel_and_downgrade(self):
        release = self.upload("2.4.0")
        self.assertEqual(self.create(release).status_code, 409)
        task = self.create(release, confirm_downgrade=True).json()["task_id"]
        self.claim()
        self.assertEqual(self.client.post("/api/v1/admin/ota/tasks/" + task + "/cancel", headers=self.csrf).status_code, 200)
        self.assertEqual(self.report(task, "downloading").status_code, 409)
        task = self.create(release, confirm_downgrade=True).json()["task_id"]
        with main.db() as c:
            c.execute("UPDATE tasks SET created=? WHERE id=?", (time.time() - 301, task))
        self.assertIsNone(self.claim())
        with main.db() as c:
            c.execute("UPDATE devices SET last_seen=NULL WHERE device_id='one'")
        self.assertEqual(self.create(release, confirm_downgrade=True).status_code, 409)

    def test_busy_cannot_cancel_and_result_unknown(self):
        task = self.create(self.upload()).json()["task_id"]
        self.claim()
        self.report(task, "downloading", percent=50)
        self.assertEqual(self.report(task, "downloading", percent=20).status_code, 409)
        self.assertEqual(self.client.post("/api/v1/admin/ota/tasks/" + task + "/cancel", headers=self.csrf).status_code, 409)
        with main.db() as c:
            c.execute("UPDATE tasks SET updated=? WHERE id=?", (time.time() - 100, task))
        result = self.client.get("/api/v1/admin/ota/tasks/" + task).json()
        self.assertTrue(result["result_pending"])
        self.assertEqual(result["phase"], "downloading")

    def test_image_failures(self):
        valid = image()
        self.assertEqual(inspect_image(valid, "wali-main-v1")["elf_sha"], "12" * 32)
        for data, board in [(valid[:-1], "wali-main-v1"), (valid, "wali-eyes-v1"),
                            (image(marker=False), "wali-main-v1"), (valid + b"junk", "wali-main-v1")]:
            with self.assertRaises(ValueError):
                inspect_image(data, board)
        corrupt = bytearray(valid)
        corrupt[500] ^= 1
        with self.assertRaises(ValueError):
            inspect_image(corrupt, "wali-main-v1")

    def test_password_change_invalidates_sessions(self):
        other = TestClient(main.app)
        self.assertEqual(other.post('/api/v1/admin/login',json={'username':'test','password':'test-password-123'}).status_code,200)
        self.assertEqual(self.client.post('/api/v1/admin/password',headers=self.csrf,
            json={'current_password':'wrong','new_password':'replacement-password-123'}).status_code,403)
        response=self.client.post('/api/v1/admin/password',headers=self.csrf,
            json={'current_password':'test-password-123','new_password':'replacement-password-123'})
        self.assertEqual(response.status_code,200)
        self.assertEqual(other.get('/api/v1/admin/session').status_code,401)
        self.assertEqual(self.client.post('/api/v1/admin/login',json={'username':'test','password':'test-password-123'}).status_code,401)
        self.assertEqual(self.client.post('/api/v1/admin/login',json={'username':'test','password':'replacement-password-123'}).status_code,200)

    def test_waiting_idle_deadline_and_status_keep_online(self):
        task=self.create(self.upload()).json()['task_id']
        self.claim()
        with main.db() as c:
            c.execute("UPDATE devices SET last_seen=NULL WHERE device_id='one'")
        self.assertEqual(self.report(task,'downloading',percent=10).status_code,200)
        device=self.client.get('/api/v1/admin/devices?q=one').json()[0]
        self.assertEqual(device['status'],'online')
        self.report(task,'failed',error='test_finish')
        task=self.create(self.upload()).json()['task_id']
        self.claim()
        with main.db() as c:
            c.execute('UPDATE tasks SET deadline=? WHERE id=?',(time.time()-1,task))
        self.assertIsNone(self.claim())
        self.assertEqual(self.client.get('/api/v1/devices/one/ota/tasks/'+task,headers=self.auth).json()['phase'],'failed')


if __name__ == "__main__":
    unittest.main()

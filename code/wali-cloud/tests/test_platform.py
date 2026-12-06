"""Contract tests use a simulated device, never the physical robot."""
import json
import sqlite3
import tempfile
import time
import unittest
from contextlib import closing
from contextlib import contextmanager
from pathlib import Path

from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect
import test_cloud as legacy

main = legacy.main


def telemetry(version="nvs-1"):
    return {"schema_version": 1, "capabilities": {"control_schema": 1, "servo_action": True, "motor_timed": True},
            "control_source": "idle", "wifi_connected": True,
            "calibration": {"version": version, "channels": [
                {"channel": 4, "minimum": 90, "maximum": 180, "preset": 140, "ms_per_degree": 20},
                {"channel": 6, "minimum": 90, "maximum": 180, "preset": 90, "ms_per_degree": 20}]}}


class PlatformTest(unittest.TestCase):
    add = legacy.CloudTest.add
    register = legacy.CloudTest.register
    upload = legacy.CloudTest.upload
    create = legacy.CloudTest.create
    claim = legacy.CloudTest.claim
    report = legacy.CloudTest.report

    def setUp(self):
        main.init_db()
        with main.db() as c:
            c.execute("DELETE FROM robots")
            c.execute("DELETE FROM audit")
            c.execute("DELETE FROM provider_configs")
        legacy.CloudTest.setUp(self)
        self.post("admin/robots", {"robot_id": "robot-1", "name": "测试瓦力", "main_device_id": "one"})
        self.send_telemetry(telemetry())

    tearDown = legacy.CloudTest.tearDown

    def post(self, path, body, status=200, headers=None):
        r = self.client.post("/api/v1/" + path, json=body, headers=self.csrf if headers is None else headers)
        self.assertEqual(r.status_code, status, r.text)
        return r.json()

    def send_telemetry(self, body, status=200):
        return self.post("devices/one/telemetry", body, status, self.auth)

    def draft(self, **extra):
        return self.post("admin/actions", {"action_id": "nod", "name": "点头", "device_id": "one", "calibration_version": "nvs-1",
                         "steps": [{"targets": [{"channel": 6, "angle": 95, "ms_per_degree": 20}], "hold_ms": 100}], **extra})

    def execute(self, id="cmd-1", **extra):
        return self.post("admin/devices/one/execute", {"command_id": id, "action_id": "nod", "action_version": 1, "mode": "trial", **extra}, 202)

    @contextmanager
    def connect(self, id="one", headers=None):
        test = self
        with self.client.websocket_connect("/api/v1/devices/" + id + "/control", headers=headers or self.auth) as socket:
            class Board:
                def send_json(self, message):
                    socket.send_json(message)

                def receive_json(self):
                    message = socket.receive_json()
                    if message.get("type") == "control.hello":
                        devices = test.client.get("/api/v1/admin/platform").json()["devices"]
                        current = next(d["telemetry"] for d in devices if d["device_id"] == id)
                        current["control_session_id"] = message["session_id"]
                        test.post(f"devices/{id}/telemetry", current, headers=headers or test.auth)
                    return message
            yield Board()

    def ack(self, ws, message, state):
        ws.send_json({"schema_version": 1, "command_id": message["command_id"], "session_id": message["session_id"], "state": state})
        for _ in range(10):
            reply = ws.receive_json()
            if reply["type"] == "ack.received":
                self.assertEqual(reply["state"], state)
                return
            self.assertNotEqual(reply["type"], "protocol.error", reply)
        self.fail("ACK receipt missing")

    def command(self, id="cmd-1"):
        r = self.client.get("/api/v1/admin/commands/" + id)
        self.assertEqual(r.status_code, 200, r.text)
        return r.json()

    def test_binding_roles_independent_status_and_no_identity_leak(self):
        r = self.post("admin/devices", {"device_id": "eyes", "board": "wali-eyes-v1", "name": "眼睛"})
        auth = {"Authorization": "Bearer " + r["token"]}
        self.post("admin/robots", {"robot_id": "robot-1", "name": "测试", "main_device_id": "one", "sub_device_id": "eyes"})
        t = telemetry()
        t["subboard"] = {"uart_reachable": True, "wifi_connected": False, "ip_address": "192.168.1.3"}
        self.send_telemetry(t)
        data = self.client.get("/api/v1/admin/platform").json()
        sub = next(d for d in data["devices"] if d["device_id"] == "eyes")
        self.assertFalse(sub["cloud_connected"])
        self.assertIsNone(sub["telemetry"])
        self.assertNotIn("token_hash", json.dumps(data))
        self.post("devices/eyes/telemetry", {"capabilities": {"display_mode": "sharingan_only", "supports_expression_override": False}}, headers=auth)
        self.post("devices/eyes/telemetry", {"capabilities": {"servo_action": True}}, 422, auth)
        self.post("devices/eyes/telemetry", {"capabilities": {"display_mode": "sharingan_only", "supports_expression_override": True}}, 422, auth)
        self.post("devices/one/telemetry", telemetry(), 403, auth)
        self.post("admin/robots", {"robot_id": "bad", "name": "错误", "main_device_id": "eyes"}, 422)
        self.post("admin/robots", {"robot_id": "robot-2", "name": "重复", "main_device_id": "one"}, 409)

    def test_immutable_calibration_and_action_versions(self):
        self.draft()
        self.post("admin/actions/nod/1/publish", {"physical_verified": False}, 422)
        self.post("admin/actions/nod/1/publish", {"physical_verified": True})
        second = self.draft(name="点头新版")
        self.assertEqual(second["version"], 2)
        actions = self.client.get("/api/v1/admin/actions").json()
        self.assertEqual(next(a for a in actions if a["version"] == 1)["name"], "点头")
        changed = telemetry()
        changed["calibration"]["channels"][1]["maximum"] = 92
        self.send_telemetry(changed, 409)
        changed["calibration"]["version"] = "nvs-2"
        self.send_telemetry(changed)
        self.assertTrue(all(a["needs_review"] for a in self.client.get("/api/v1/admin/actions").json()))
        self.post("admin/actions/nod/1/publish", {"physical_verified": True}, 409)
        with self.connect() as ws:
            ws.receive_json()
            self.post("admin/devices/one/execute", {"action_id": "nod", "action_version": 1}, 409)

    def test_ranges_speed_steps_and_duration_are_validated(self):
        base = {"action_id": "bad", "name": "测试", "device_id": "one", "calibration_version": "nvs-1"}
        target = {"channel": 6, "angle": 95, "ms_per_degree": 20}
        for steps in ([{"targets": [{**target, "angle": 181}]}],
                      [{"targets": [{**target, "angle": 89}]}],
                      [{"targets": [target, target]}],
                      [{"targets": [{**target, "channel": 7}]}],
                      [{"targets": [{**target, "ms_per_degree": 120}]}],
                      [{"targets": [target]}] * 21,
                      [{"targets": [target], "hold_ms": 10000}] * 3):
            self.post("admin/actions", {**base, "steps": steps}, 422)
        self.post("admin/devices/one/motor", {"a": 0, "b": 0, "duration_ms": 2001}, 422)
        self.post("admin/actions", {**base, "steps": [{"targets": [target]}], "gpio": 1}, 422)

    def test_control_ack_timeline_idempotency_and_no_offline_queue(self):
        self.draft()
        self.post("admin/devices/one/execute", {"action_id": "nod", "action_version": 1, "mode": "trial"}, 409)
        with self.connect() as ws:
            hello = ws.receive_json()
            self.assertEqual(hello["schema_version"], 1)
            first = self.execute()
            self.assertEqual(self.execute()["command_id"], first["command_id"])
            self.post("admin/devices/one/execute", {"command_id": "cmd-1", "action_id": "other", "action_version": 1, "mode": "trial"}, 409)
            msg = ws.receive_json()
            self.assertEqual(msg["session_id"], hello["session_id"])
            self.assertIn("plan", msg["payload"])
            self.assertNotIn("request", msg["payload"])
            self.assertEqual(self.command()["state"], "delivered")
            for state in ("accepted", "accepted", "running", "completed", "completed"):
                self.ack(ws, msg, state)
            history = self.command()
            self.assertEqual([e["state"] for e in history["events"]], ["created", "delivered", "accepted", "running", "completed"])
        self.assertEqual(self.command()["state"], "completed")

    def test_wrong_session_invalid_ack_and_disconnect_unknown(self):
        self.draft()
        with self.connect() as ws:
            old = ws.receive_json()["session_id"]
            self.execute()
            msg = ws.receive_json()
            ws.send_json({"command_id": "cmd-1", "session_id": "old", "state": "completed"})
            self.assertEqual(ws.receive_json()["type"], "protocol.error")
            self.ack(ws, msg, "accepted")
            self.ack(ws, msg, "running")
        self.assertEqual(self.command()["state"], "unknown")
        with self.connect() as ws:
            new = ws.receive_json()["session_id"]
            self.assertNotEqual(old, new)
            ws.send_json({"type": "ping", "session_id": new})
            self.assertEqual(ws.receive_json()["type"], "pong")
            # The old command is not delivered to the new connection.
            self.assertEqual(self.command()["state"], "unknown")

    def test_stop_preempts_and_cancels_only_on_device_confirmation(self):
        self.draft()
        with self.connect() as ws:
            ws.receive_json()
            self.execute()
            msg = ws.receive_json()
            self.ack(ws, msg, "accepted")
            self.ack(ws, msg, "running")
            self.post("admin/devices/one/stop", {"command_id": "stop-1", "behavior": "disable_pwm"}, 202)
            stop = ws.receive_json()
            self.assertEqual(stop["type"], "control.stop")
            self.assertTrue(stop["payload"]["wheels_zero"])
            self.assertEqual(self.command()["state"], "running")
            for state in ("accepted", "running", "completed"):
                self.ack(ws, stop, state)
            self.assertEqual(self.command()["state"], "cancelled")

    def test_ota_motion_mutex_and_manual_priority(self):
        self.draft()
        release = self.upload()
        with self.connect() as ws:
            ws.receive_json()
            self.execute()
            msg = ws.receive_json()
            self.ack(ws, msg, "accepted")
            self.ack(ws, msg, "running")
            task = self.create(release).json()["task_id"]
            self.claim()
            self.assertEqual(self.report(task, "downloading").status_code, 409)
            self.post("admin/robots", {"robot_id": "robot-1", "name": "换绑", "main_device_id": "two"}, 409)
            self.ack(ws, msg, "completed")
            self.assertEqual(self.report(task, "downloading").status_code, 200)
            self.post("admin/devices/one/motor", {"a": 10, "b": 10, "duration_ms": 100}, 409)
            self.post("admin/devices/one/stop", {"behavior": "return_preset"}, 409)
            # Stop remains available during an OTA task.
            self.post("admin/devices/one/stop", {"behavior": "wheels_zero"}, 202)

    def test_expiry_unknown_timeout_and_restart_recovery(self):
        self.draft()
        with self.connect() as ws:
            ws.receive_json()
            self.execute()
            msg = ws.receive_json()
            self.ack(ws, msg, "accepted")
            with main.db() as c:
                c.execute("UPDATE commands SET deadline=? WHERE command_id='cmd-1'", (time.time() - 1,))
            self.assertEqual(self.command()["state"], "unknown")
            self.post("admin/devices/one/motor", {"a": 1, "b": 1, "duration_ms": 10}, 409)
        with self.connect() as ws:
            ws.receive_json()
            self.execute(id="cmd-2")
            ws.receive_json()
            with main.db() as c:
                main.control.recover(c)
            self.assertEqual(self.command("cmd-2")["state"], "unknown")

    def test_control_authentication_and_duplicate_connections(self):
        with self.connect() as ws:
            ws.receive_json()
            for device, headers in (("one", self.auth), ("two", self.auth), ("one", {"Authorization": "Bearer invalid"})):
                with self.assertRaises(WebSocketDisconnect):
                    with self.connect(device, headers) as duplicate:
                        duplicate.receive_json()
        anonymous = TestClient(main.app)
        self.assertEqual(anonymous.get("/api/v1/admin/platform").status_code, 401)
        self.post("admin/robots", {"robot_id": "bad", "name": "测试"}, 403, {})

    def test_motor_limit_and_stale_capabilities(self):
        with self.connect() as ws:
            ws.receive_json()
            self.post("admin/devices/one/motor", {"a": 10, "b": -10, "duration_ms": 500}, 202)
            msg = ws.receive_json()
            self.assertEqual(msg["payload"]["watchdog_ms"], 2000)
            self.assertEqual(msg["payload"]["reverse_zero_ms"], 100)
            for state in ("accepted", "running", "completed"):
                self.ack(ws, msg, state)
            with main.db() as c:
                c.execute("UPDATE telemetry SET updated=? WHERE device_id='one'", (time.time() - 91,))
            self.post("admin/devices/one/motor", {"a": 1, "b": 1, "duration_ms": 100}, 409)

    def test_wheel_stop_does_not_claim_servo_cancelled(self):
        self.draft()
        with self.connect() as ws:
            ws.receive_json()
            self.execute()
            action = ws.receive_json()
            self.ack(ws, action, "accepted")
            self.ack(ws, action, "running")
            self.post("admin/devices/one/stop", {"behavior": "wheels_zero"}, 202)
            stop = ws.receive_json()
            self.assertEqual(stop["payload"]["target_commands"], [])
            for state in ("accepted", "running", "completed"):
                self.ack(ws, stop, state)
            self.assertEqual(self.command()["state"], "running")
            self.ack(ws, action, "completed")

    def test_device_revocation_is_independent(self):
        with self.connect() as ws:
            ws.receive_json()
            self.post("admin/devices/one/revoke", {})
        self.assertEqual(self.client.get("/api/v1/devices/one/config", headers=self.auth).status_code, 401)
        self.assertEqual(self.client.get("/api/v1/devices/two/config", headers=self.auth2).status_code, 200)
        self.post("admin/devices", {"device_id": "one", "name": "错误板型", "board": "wali-eyes-v1"}, 409)
        token = self.post("admin/devices", {"device_id": "one", "name": "重新接入", "board": "wali-main-v1"})["token"]
        self.assertEqual(self.client.get("/api/v1/devices/one/config", headers={"Authorization": "Bearer " + token}).status_code, 200)
        self.assertEqual(self.client.get("/api/v1/devices/one/config", headers=self.auth).status_code, 401)

    def test_new_session_requires_fresh_session_telemetry(self):
        with self.client.websocket_connect("/api/v1/devices/one/control", headers=self.auth) as ws:
            hello = ws.receive_json()
            self.post("admin/devices/one/motor", {"a": 1, "b": 1, "duration_ms": 100}, 409)
            bad = telemetry()
            bad["control_session_id"] = "stale-session"
            self.send_telemetry(bad, 409)
            current = telemetry()
            current["control_session_id"] = hello["session_id"]
            self.send_telemetry(current)
            self.post("admin/devices/one/motor", {"a": 0, "b": 0, "duration_ms": 100}, 202)
            self.assertEqual(ws.receive_json()["type"], "motor.timed")

    def test_expired_delivery_does_not_accept_late_ack(self):
        self.draft()
        with self.connect() as ws:
            ws.receive_json()
            self.execute()
            msg = ws.receive_json()
            with main.db() as c:
                c.execute("UPDATE commands SET expires=? WHERE command_id='cmd-1'", (time.time() - 1,))
            ws.send_json({"command_id": msg["command_id"], "session_id": msg["session_id"], "state": "accepted"})
            self.assertEqual(ws.receive_json()["type"], "protocol.error")
            self.assertEqual(self.command()["state"], "unknown")

    def test_provider_metadata_never_returns_keys(self):
        self.post("admin/providers", {"kind": "llm", "provider": "待选择", "model": "", "secret_env": "WALI_PROVIDER_LLM_KEY"})
        self.post("admin/providers", {"kind": "llm", "api_key": "forbidden"}, 422)
        data = self.client.get("/api/v1/admin/providers").json()
        self.assertEqual(data["voice_status"], "not_integrated")
        self.assertFalse(next(x for x in data["items"] if x["kind"] == "llm")["secret_configured"])


class MigrationTest(unittest.TestCase):
    def test_old_ota_records_survive_repeatable_migration(self):
        previous_root, previous_db = main.ROOT, main.DB_PATH
        with tempfile.TemporaryDirectory() as directory:
            try:
                main.ROOT = Path(directory)
                main.DB_PATH = Path(directory) / "data/wali.db"
                main.DB_PATH.parent.mkdir()
                with closing(sqlite3.connect(main.DB_PATH)) as c:
                    c.execute("CREATE TABLE devices(device_id TEXT PRIMARY KEY,name TEXT,device_type TEXT,firmware_version TEXT,ip_address TEXT,last_seen TEXT,created_at TEXT)")
                    c.execute("INSERT INTO devices VALUES('legacy','旧设备','mainboard','2.5.0',NULL,NULL,'2026-10-14')")
                    c.commit()
                main.init_db()
                with main.db() as c:
                    c.execute("INSERT INTO releases VALUES('r','{}','历史固件','2026-10-14')")
                    c.execute("INSERT INTO tasks(id,device_id,release_id,phase) VALUES('t','legacy','r','success')")
                    c.execute("INSERT INTO task_events(task_id,phase) VALUES('t','success')")
                main.init_db()
                main.init_db()
                with main.db() as c:
                    self.assertEqual(c.execute("SELECT name FROM devices WHERE device_id='legacy'").fetchone()[0], "旧设备")
                    self.assertEqual(c.execute("SELECT phase FROM tasks WHERE id='t'").fetchone()[0], "success")
                    self.assertEqual(c.execute("SELECT count(*) FROM task_events").fetchone()[0], 1)
                    self.assertEqual(c.execute("SELECT count(*) FROM platform_schema").fetchone()[0], 1)
                    self.assertEqual(c.execute("PRAGMA integrity_check").fetchone()[0], "ok")
            finally:
                main.ROOT, main.DB_PATH = previous_root, previous_db


if __name__ == "__main__":
    unittest.main()

"""Simulated XiaoZhi RPC and device contracts; no production credentials/hardware."""
import asyncio
import json
import os
import unittest
from unittest.mock import patch

from test_platform import PlatformTest, main, telemetry
from xiaozhi_mcp import Bridge, Configuration


class MCPTest(PlatformTest):
    # Reuse device fixtures without rerunning the inherited platform suite.
    def setUp(self):
        main.app.state.mcp.path.unlink(missing_ok=True)
        super().setUp()
        self.bridge = main.app.state.mcp
        self.bridge.config = Configuration(robot_id="robot-1", endpoint="wss://api.xiaozhi.me/mcp/?token=TEST_SECRET")

    def tearDown(self):
        super().tearDown()
        self.bridge.path.unlink(missing_ok=True)

    def rpc(self, method, params=None, rid=1):
        return self.bridge.dispatch(json.dumps({"jsonrpc": "2.0", "id": rid, "method": method, "params": params or {}}))

    def tool(self, name, args=None):
        self.bridge.initialized = True
        return self.rpc("tools/call", {"name": name, "arguments": args or {}})

    def test_mcp_configuration_authorization_and_secret_redaction(self):
        payload = {"robot_id": "robot-1", "endpoint": "wss://api.xiaozhi.me/mcp/?token=TEST_SECRET", "enabled": False}
        self.post("admin/mcp", payload, 403, {})
        for endpoint in ("ws://api.xiaozhi.me/mcp/?token=TEST_SECRET", "wss://evil.example/mcp/?token=TEST_SECRET", "wss://api.xiaozhi.me:8080/mcp/?token=TEST_SECRET", "wss://api.xiaozhi.me/mcp/?token=TEST_SECRET&extra=x"):
            result = self.post("admin/mcp", {**payload, "endpoint": endpoint}, 422)
            self.assertNotIn("TEST_SECRET", json.dumps(result))
        result = self.post("admin/mcp", payload)
        self.assertEqual(result["state"], "disabled")
        for result in (result, self.client.get("/api/v1/admin/mcp").json(), self.client.get("/api/v1/admin/audit").json()):
            self.assertNotIn("TEST_SECRET", json.dumps(result))
        if os.name != "nt":
            self.assertEqual(self.bridge.path.stat().st_mode & 0o777, 0o600)
        self.assertEqual(self.post("admin/mcp/disable", {})["state"], "disabled")

    def test_mcp_handshake_schema_and_invalid_messages(self):
        self.assertEqual(self.rpc("tools/list")["error"]["code"], -32000)
        self.assertEqual(self.rpc("initialize")["result"]["protocolVersion"], "2024-11-05")
        tools = self.rpc("tools/list")["result"]["tools"]
        self.assertEqual(len(tools), 5)
        self.assertFalse(any("motor" in t["name"] for t in tools))
        self.assertTrue(self.bridge.tools_listed)
        self.assertEqual(self.bridge.state, "ready")
        self.assertEqual(self.bridge.dispatch("bad")["error"]["code"], -32700)
        self.assertEqual(self.bridge.dispatch("[]")["error"]["code"], -32600)
        self.assertEqual(self.rpc("other")["error"]["code"], -32601)
        self.assertEqual(self.rpc("tools/list", {"cursor": "bad"})["error"]["code"], -32602)
        self.assertIsNone(self.rpc("tools/call", {"name": "perform_action"}, rid=None))
        self.assertEqual(self.tool("perform_action", {"angle": 90})["error"]["code"], -32602)

    def test_mcp_published_only_offline_and_idempotent_device_completion(self):
        self.draft()
        data = self.tool("list_actions")
        self.assertEqual(json.loads(data["result"]["content"][0]["text"])["actions"], [])
        args = {"action_id": "nod", "action_version": 1, "request_id": "voice-001"}
        self.assertTrue(self.tool("perform_action", args)["result"]["isError"])
        self.post("admin/actions/nod/1/publish", {"physical_verified": True})
        with self.connect() as ws:
            ws.receive_json()
            self.assertTrue(json.loads(self.tool("list_actions")["result"]["content"][0]["text"])["actions"])
            result = self.tool("perform_action", args)["result"]
            self.assertFalse(result["isError"], result)
            first = json.loads(result["content"][0]["text"])
            self.assertEqual(first["state"], "created")
            second = json.loads(self.tool("perform_action", args)["result"]["content"][0]["text"])
            self.assertEqual(first["command_id"], second["command_id"])
            msg = ws.receive_json()
            for state in ("accepted", "running", "completed"):
                self.ack(ws, msg, state)
            result = json.loads(self.tool("get_command_status", {"command_id": first["command_id"]})["result"]["content"][0]["text"])
            self.assertEqual(result["state"], "completed")
            # Stable request_id cannot execute a second movement after completion.
            self.assertEqual(json.loads(self.tool("perform_action", args)["result"]["content"][0]["text"])["state"], "completed")
            self.draft()
            self.post("admin/actions/nod/2/publish", {"physical_verified": True})
            self.assertTrue(self.tool("perform_action", {**args, "action_version": 2})["result"]["isError"])

    def test_mcp_scope_calibration_and_ota_gate(self):
        self.draft()
        self.post("admin/actions/nod/1/publish", {"physical_verified": True})
        args = {"action_id": "nod", "action_version": 1, "request_id": "voice-002"}
        with self.connect() as ws:
            ws.receive_json()
            self.post("admin/robots", {"robot_id": "other", "name": "其他", "main_device_id": "two"})
            self.bridge.config = self.bridge.config.model_copy(update={"robot_id": "other"})
            self.assertEqual(json.loads(self.tool("list_actions")["result"]["content"][0]["text"])["actions"], [])
            self.assertTrue(self.tool("perform_action", args)["result"]["isError"])
            self.bridge.config = self.bridge.config.model_copy(update={"robot_id": "robot-1"})
            release = self.upload()
            self.create(release)
            self.assertTrue(self.tool("perform_action", args)["result"]["isError"])
        changed = telemetry("nvs-2")
        self.send_telemetry(changed)
        self.assertEqual(json.loads(self.tool("list_actions")["result"]["content"][0]["text"])["actions"], [])

    def test_mcp_transport_handshake_shutdown_and_redacted_failure(self):
        bridge = Bridge(main.app, main)
        bridge.config = self.bridge.config
        sent = []
        received = asyncio.Event()

        class Socket:
            async def __aenter__(self):
                return self

            async def __aexit__(self, *args):
                return False

            async def __aiter__(self):
                yield json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize"})
                yield json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
                received.set()
                await asyncio.Event().wait()

            async def send(self, raw):
                sent.append(json.loads(raw))

        async def scenario():
            with patch("xiaozhi_mcp.connect", return_value=Socket()):
                bridge.task = asyncio.create_task(bridge.run())
                await asyncio.wait_for(received.wait(), 2)
                self.assertEqual(bridge.state, "ready")
                self.assertEqual(len(sent), 2)
                await bridge.close()
                self.assertIsNone(bridge.task)
            with patch("xiaozhi_mcp.connect", side_effect=RuntimeError("TEST_SECRET")):
                bridge.task = asyncio.create_task(bridge.run())
                await asyncio.sleep(.02)
                self.assertEqual(bridge.state, "retrying")
                self.assertNotIn("TEST_SECRET", json.dumps(bridge.status()))
                await bridge.close()
        asyncio.run(scenario())


# PlatformTest is a reusable fixture; collect only MCP-specific methods here.
for _name in list(vars(PlatformTest)):
    if _name.startswith("test_"):
        setattr(MCPTest, _name, None)
del PlatformTest

if __name__ == "__main__":
    unittest.main()

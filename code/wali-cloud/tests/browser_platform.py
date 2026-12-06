"""Optional UI verification: pip install playwright; uses local Chrome, no robot."""
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import httpx
from playwright.sync_api import sync_playwright
from websockets.sync.client import connect

APP = Path(__file__).resolve().parents[1] / "app"
ARTIFACTS = Path(sys.argv[1] if len(sys.argv) > 1 else ".tmp/platform-qa").resolve()
ARTIFACTS.mkdir(parents=True, exist_ok=True)


def verify():
    with tempfile.TemporaryDirectory(prefix="wali-browser-") as directory:
        os.environ.update(WALI_ROOT=directory, WALI_COOKIE_SECURE="0", PYTHONPATH=str(APP))
        sys.path.insert(0, str(APP))
        import main
        main.init_db()
        with main.db() as c:
            c.execute("INSERT INTO admin VALUES(?,?)", ("ui-test", main.password_hash("temporary-ui-test-password")))
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        base = f"http://127.0.0.1:{port}"
        os.environ["WALI_PUBLIC_URL"] = base
        with (ARTIFACTS / "server.log").open("w", encoding="utf-8") as log:
            process = subprocess.Popen([sys.executable, "-m", "uvicorn", "main:app", "--host", "127.0.0.1", "--port", str(port)],
                                       cwd=APP, stdout=log, stderr=log,
                                       creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
            try:
                for _ in range(60):
                    try:
                        if httpx.get(base + "/health").status_code == 200:
                            break
                    except httpx.ConnectError:
                        time.sleep(.1)
                else:
                    raise AssertionError("Test server did not become ready")
                with httpx.Client(base_url=base) as client:
                    csrf = client.post("/api/v1/admin/login", json={"username": "ui-test", "password": "temporary-ui-test-password"}).json()["csrf"]
                    headers = {"X-CSRF-Token": csrf}
                    main_token = None
                    for id, board, name in (("ui-main", "wali-main-v1", "瓦力主板"), ("ui-sub", "wali-eyes-v1", "瓦力双眼")):
                        result = client.post("/api/v1/admin/devices", headers=headers, json={"device_id": id, "board": board, "name": name})
                        assert result.status_code == 200, result.text
                        token = result.json()["token"]
                        if id == "ui-main":
                            main_token = token
                        data = {"capabilities": {"display_mode": "sharingan_only"}} if id == "ui-sub" else {
                            "capabilities": {"control_schema": 1, "servo_action": True, "motor_timed": True}, "control_source": "idle",
                            "subboard": {"uart_reachable": True, "wifi_connected": True}, "wifi_connected": True,
                            "calibration": {"version": "ui-nvs-1", "channels": [{"channel": 4, "minimum": 90, "maximum": 180, "preset": 140, "ms_per_degree": 20}]}}
                        assert client.post(f"/api/v1/devices/{id}/telemetry", headers={"Authorization": "Bearer " + token}, json=data).status_code == 200
                    with sync_playwright() as pw:
                        executable = os.environ.get("WALI_TEST_CHROME", r"C:\Program Files\Google\Chrome\Application\chrome.exe")
                        browser = pw.chromium.launch(executable_path=executable, headless=True)
                        page = browser.new_page(viewport={"width": 1440, "height": 1100}, device_scale_factor=1)
                        errors = []
                        page.on("pageerror", lambda e: errors.append(str(e)))
                        page.goto(base + "/admin/platform/")
                        page.locator('#loginForm [name="username"]').fill("ui-test")
                        page.locator('#loginForm [name="password"]').fill("temporary-ui-test-password")
                        page.locator('#loginForm button').click()
                        page.locator('#workspace').wait_for(state="visible")
                        page.locator('#bindMain option[value="ui-main"]').wait_for(state="attached")
                        page.locator('#robotForm [name="robot_id"]').fill("ui-robot")
                        page.locator('#robotForm [name="name"]').fill("工作室瓦力")
                        page.locator('#bindMain').select_option("ui-main")
                        page.locator('#bindSub').select_option("ui-sub")
                        page.locator('#robotForm button').click()
                        page.get_by_role("heading", name="工作室瓦力").wait_for()
                        page.get_by_role("button", name="编辑绑定").click()
                        assert page.locator('#robotForm [name="name"]').input_value() == "工作室瓦力"
                        page.screenshot(path=str(ARTIFACTS / "desktop-overview.png"), full_page=True)
                        page.locator('[data-tab="mechanical"]').click()
                        page.locator('#controlDevice').select_option("ui-main")
                        assert page.locator('#trialRun').is_disabled()
                        assert page.locator('#motorRun').is_disabled()
                        assert "尚未建立独立控制连接" in page.locator('#controlReadiness').inner_text()
                        page.locator('[data-tab="actions"]').click()
                        page.locator('#newAction').click()
                        page.locator('#actionForm [name="action_id"]').fill("shake")
                        page.locator('#actionForm [name="name"]').fill("摇头草稿")
                        page.locator('#editorDevice').select_option("ui-main")
                        page.locator('#targetRows input[type="checkbox"]').check()
                        page.locator('#targetRows [data-field="angle"]').fill("143")
                        page.locator('#addStep').click()
                        assert "143°" in page.locator('#stepList').inner_text()
                        page.get_by_role("button", name="保存新草稿").click()
                        page.get_by_role("heading", name="摇头草稿 · v1").wait_for()
                        page.get_by_role("button", name="复制 / 新版本").click()
                        assert page.locator('#actionForm [name="name"]').input_value() == "摇头草稿"
                        page.locator('#closeEditor').click()
                        page.get_by_role("button", name="发布", exact=True).click()
                        page.locator('#publishConfirm').click()
                        assert page.locator('#publishDialog').is_visible()
                        assert "请先完成" in page.locator('#message').inner_text()
                        page.locator('#publishCancel').click()
                        page.locator('[data-tab="mcp"]').click()
                        page.wait_for_function("document.querySelector('#mcpStatus').textContent.includes('待配置')")
                        page.locator('#mcpEndpoint').fill('wss://invalid.example/mcp/?token=UI_TEST_SECRET')
                        page.locator('#mcpForm button[type=button]').wait_for()
                        page.locator('#mcpForm button').first.click()
                        page.wait_for_function("document.querySelector('#message').textContent.includes('官方')")
                        assert page.locator('#mcpEndpoint').input_value() == ''
                        assert 'UI_TEST_SECRET' not in page.locator('body').inner_text()
                        result = client.post('/api/v1/admin/mcp', headers=headers, json={
                            'robot_id': 'ui-robot', 'endpoint': 'wss://api.xiaozhi.me/mcp/?token=UI_TEST_SECRET', 'enabled': False})
                        assert result.status_code == 200
                        page.wait_for_function("document.querySelector('#mcpStatus').textContent.includes('已停用')")
                        page.screenshot(path=str(ARTIFACTS / 'desktop-mcp.png'), full_page=True)
                        page.locator('[data-tab="providers"]').click()
                        page.locator('#providerForm [name="kind"]').select_option("llm")
                        page.locator('#providerForm [name="provider"]').fill("待选择")
                        page.locator('#providerForm button').click()
                        page.wait_for_function("document.querySelector('#providerList').textContent.includes('待选择')")
                        page.locator('[data-tab="overview"]').click()
                        page.set_viewport_size({"width": 390, "height": 844})
                        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "Mobile page overflow"
                        page.screenshot(path=str(ARTIFACTS / "mobile-overview.png"), full_page=True)
                        page.locator('[data-tab="mcp"]').click()
                        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "Mobile MCP overflow"
                        page.screenshot(path=str(ARTIFACTS / 'mobile-mcp.png'), full_page=True)
                        page.locator('[data-tab="actions"]').click()
                        page.locator('#newAction').click()
                        page.locator('#editorDevice').select_option("ui-main")
                        page.screenshot(path=str(ARTIFACTS / "mobile-editor.png"), full_page=True)
                        assert not errors, errors
                        browser.close()
                        print("Browser QA passed: login, binding/edit, offline guards, action creation/copy, publication guard, provider save, mobile layout; no JS errors.")
                    with connect(base.replace("http://", "ws://") + "/api/v1/devices/ui-main/control", additional_headers={"Authorization": "Bearer " + main_token}) as ws:
                        import json
                        hello = json.loads(ws.recv(timeout=3))
                        assert hello["type"] == "control.hello"
                        data = client.get("/api/v1/admin/platform").json()
                        telemetry = next(d["telemetry"] for d in data["devices"] if d["device_id"] == "ui-main")
                        telemetry["control_session_id"] = hello["session_id"]
                        assert client.post("/api/v1/devices/ui-main/telemetry", headers={"Authorization": "Bearer " + main_token}, json=telemetry).status_code == 200
                        r = client.post("/api/v1/admin/devices/ui-main/motor", headers=headers,
                                        json={"command_id": "real-socket-smoke", "a": 0, "b": 0, "duration_ms": 100})
                        assert r.status_code == 202, r.text
                        command = json.loads(ws.recv(timeout=3))
                        assert command["type"] == "motor.timed", command
                        for state in ("accepted", "running", "completed"):
                            ws.send(json.dumps({"command_id": command["command_id"], "session_id": hello["session_id"], "state": state}))
                            receipt = json.loads(ws.recv(timeout=3))
                            assert receipt["type"] == "ack.received", receipt
                        result = client.get("/api/v1/admin/commands/real-socket-smoke").json()
                        assert result["state"] == "completed"
                        print("Uvicorn WebSocket smoke passed: real socket authentication, command delivery and device ACK sequence.")
            finally:
                process.terminate()
                process.wait(timeout=15)


if __name__ == "__main__":
    verify()

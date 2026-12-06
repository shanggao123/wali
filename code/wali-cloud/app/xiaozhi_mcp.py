"""Outgoing XiaoZhi MCP WebSocket bridge, scoped to one explicitly selected robot.

Wire compatibility follows 78/mcp-calculator and XiaoZhi's 2024-11-05 MCP
implementation. No public unauthenticated tools/call HTTP endpoint is installed.
"""
import asyncio
import contextlib
import hashlib
import json
import logging
import os
import time
import uuid
from urllib.parse import parse_qs, urlsplit

from fastapi import Depends, HTTPException
from pydantic import Field, SecretStr, ValidationError
from websockets.asyncio.client import connect

from control import ID, Execute, Stop, Strict, audit, calibration, reap, validate_plan


class Configuration(Strict):
    robot_id: str = Field(pattern=ID)
    endpoint: SecretStr
    enabled: bool = True


class ActionArguments(Strict):
    action_id: str = Field(pattern=ID)
    action_version: int = Field(ge=1)
    request_id: str = Field(pattern=ID, description="每次新动作生成唯一标识；重试必须复用，禁止复用标识执行不同动作")


class CommandArguments(Strict):
    command_id: str = Field(pattern=ID)


class StopArguments(Strict):
    request_id: str = Field(pattern=ID)


class Empty(Strict):
    pass


TOOLS = [
    ("get_robot_status", "查询这台瓦力主板的真实上报与控制连接。缺失值未知，不可推断机械已就绪。", Empty),
    ("list_actions", "列出可语音调用的已实物确认发布且校准有效的动作及版本；禁止自行编造动作。", Empty),
    ("perform_action", "执行 list_actions 返回的动作及精确版本。先确认用户要求；只创建命令，必须查询结果，禁止声称已完成。", ActionArguments),
    ("get_command_status", "查询命令 ACK 状态。completed 仅是设备报告软件完成，unknown 表示结果待确认。", CommandArguments),
    ("stop_motion", "紧急停止这台瓦力：取消动作、车轮归零、关闭舵机 PWM（失去保持力）。需要用户明确要求停止。", StopArguments),
]


def validate_endpoint(endpoint):
    try:
        parts = urlsplit(endpoint)
        query = parse_qs(parts.query, strict_parsing=True)
        valid = (parts.scheme == "wss" and parts.hostname == "api.xiaozhi.me"
                 and parts.port in (None, 443) and not parts.username and not parts.password
                 and parts.path == "/mcp/" and not parts.fragment
                 and set(query) == {"token"} and len(query["token"]) == 1
                 and 1 <= len(query["token"][0]) <= 4096
                 and not any(ch.isspace() for ch in endpoint))
    except (ValueError, TypeError):
        valid = False
    if not valid:
        raise HTTPException(422, "请填写小智官方 wss MCP 接入点（含 token），不接受其他主机或协议")


class Bridge:
    def __init__(self, app, host):
        self.app, self.host = app, host
        self.task = None
        self.state = "not_configured"
        self.last_error = ""
        self.initialized = False
        self.tools_listed = False
        self.connected_at = None
        self.config = None

    @property
    def path(self):
        return self.host.ROOT / "data/xiaozhi-mcp.json"

    def load(self):
        if not self.path.exists():
            return None
        data = json.loads(self.path.read_text(encoding="utf-8"))
        config = Configuration.model_validate(data)
        validate_endpoint(config.endpoint.get_secret_value())
        return config

    def save(self, config):
        # Secret file is never exposed by GET, logs, validation messages or audit.
        self.path.parent.mkdir(parents=True, exist_ok=True)
        target = self.path.with_name(".xiaozhi-mcp-" + uuid.uuid4().hex)
        try:
            fd = os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "w", encoding="utf-8") as out:
                out.write(json.dumps({"robot_id": config.robot_id, "enabled": config.enabled,
                                      "endpoint": config.endpoint.get_secret_value()}))
                out.flush()
                os.fsync(out.fileno())
            os.replace(target, self.path)
        finally:
            target.unlink(missing_ok=True)

    def status(self):
        return {"state": self.state, "configured": self.config is not None,
                "robot_id": self.config.robot_id if self.config else None,
                "enabled": self.config.enabled if self.config else False,
                "initialized": self.initialized, "tools_listed": self.tools_listed,
                "connected_at": self.connected_at, "last_error": self.last_error}

    async def start(self):
        await self.close()
        try:
            self.config = self.load()
        except Exception:
            self.state, self.last_error = "configuration_error", "invalid_saved_configuration"
            return
        self.last_error = ""
        if not self.config:
            self.state = "not_configured"
        elif not self.config.enabled:
            self.state = "disabled"
        else:
            self.state = "connecting"
            self.task = asyncio.create_task(self.run())

    async def close(self):
        if self.task:
            self.task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self.task
            self.task = None
        self.initialized = self.tools_listed = False
        self.connected_at = None

    async def run(self):
        delay = 1
        # Isolated quiet logger: websocket exceptions can contain the token URL.
        quiet = logging.Logger("wali.mcp.transport", level=logging.CRITICAL + 1)
        while True:
            self.initialized = self.tools_listed = False
            self.state = "connecting"
            try:
                async with connect(self.config.endpoint.get_secret_value(), proxy=None,
                                   open_timeout=15, max_size=65536, max_queue=8,
                                   ping_interval=20, ping_timeout=20, logger=quiet) as ws:
                    self.state, self.connected_at = "connected", time.time()
                    self.last_error = ""
                    delay = 1
                    async for raw in ws:
                        response = self.dispatch(raw)
                        if response is not None:
                            await ws.send(json.dumps(response, ensure_ascii=False))
            except asyncio.CancelledError:
                raise
            except Exception:
                # Do not record exception repr: may include request URL/remote payload.
                self.last_error = "connection_failed_or_closed"
            self.state, self.connected_at = "retrying", None
            self.initialized = self.tools_listed = False
            await asyncio.sleep(delay)
            delay = min(delay * 2, 60)

    def dispatch(self, raw):
        def error(code, message, request_id=None):
            return {"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": message}}
        try:
            message = json.loads(raw)
        except (ValueError, TypeError):
            return error(-32700, "Parse error")
        if not isinstance(message, dict) or message.get("jsonrpc") != "2.0" or not isinstance(message.get("method"), str):
            return error(-32600, "Invalid request")
        rid = message.get("id")
        if rid is not None and (isinstance(rid, bool) or not isinstance(rid, (int, str))):
            return error(-32600, "Invalid request id")
        # Notifications never execute actuator tools.
        if rid is None:
            return None
        method, params = message["method"], message.get("params", {})
        if not isinstance(params, dict):
            return error(-32602, "Invalid params", rid)
        if method == "initialize":
            self.initialized = True
            result = {"protocolVersion": "2024-11-05", "capabilities": {"tools": {"listChanged": False}},
                      "serverInfo": {"name": "wali-cloud", "version": "0.4.0"},
                      "instructions": "仅操作绑定整机。先列出动作，使用唯一 request_id 去重；创建或送达不等于完成。"}
        elif method == "ping":
            result = {}
        elif not self.initialized:
            return error(-32000, "Initialize first", rid)
        elif method == "tools/list":
            if params.get("cursor"):
                return error(-32602, "Invalid cursor", rid)
            result = {"tools": [{"name": name, "description": desc, "inputSchema": model.model_json_schema()}
                                for name, desc, model in TOOLS]}
            self.tools_listed = True
            self.state = "ready"
        elif method == "tools/call":
            try:
                result = {"content": [{"type": "text", "text": json.dumps(self.call(params), ensure_ascii=False)}], "isError": False}
            except HTTPException as exc:
                result = {"content": [{"type": "text", "text": str(exc.detail)}], "isError": True}
            except (ValidationError, ValueError, TypeError):
                return error(-32602, "Invalid tool arguments", rid)
            except Exception:
                return error(-32603, "Internal error", rid)
        else:
            return error(-32601, "Method not found", rid)
        return {"jsonrpc": "2.0", "id": rid, "result": result}

    def call(self, params):
        if not self.config or not self.config.enabled:
            raise HTTPException(409, "MCP 未启用")
        definition = next((x for x in TOOLS if x[0] == params.get("name")), None)
        if definition is None:
            raise ValueError("unknown_tool")
        args = definition[2].model_validate(params.get("arguments", {}))
        with self.host.db() as c:
            reap(c)
            row = c.execute("SELECT d.device_id,d.token_hash FROM robot_boards b JOIN devices d ON b.device_id=d.device_id WHERE b.robot_id=? AND b.role='main'", (self.config.robot_id,)).fetchone()
            if not row or not row["token_hash"]:
                raise HTTPException(409, "绑定整机缺少有效主板")
            device_id = row["device_id"]
            if definition[0] == "get_robot_status":
                tele = c.execute("SELECT payload,updated FROM telemetry WHERE device_id=?", (device_id,)).fetchone()
                session = c.execute("SELECT id FROM control_sessions WHERE device_id=? AND closed IS NULL AND last_seen>?", (device_id, time.time() - 10)).fetchone()
                return {"robot_id": self.config.robot_id, "device_id": device_id, "control_connected": bool(session),
                        "telemetry": json.loads(tele["payload"]) if tele else None,
                        "telemetry_stale": not tele or time.time() - tele["updated"] > 90}
            if definition[0] == "list_actions":
                result = []
                for action in c.execute("SELECT * FROM action_versions WHERE device_id=? AND state='published' AND physical_verified=1 ORDER BY action_id,version DESC LIMIT 200", (device_id,)):
                    try:
                        snap = calibration(c, device_id)
                        if snap["version"] != action["calibration_version"]:
                            continue
                        validate_plan(json.loads(action["plan"]), snap)
                    except HTTPException:
                        continue
                    result.append({k: action[k] for k in ("action_id", "version", "name", "description")})
                return {"actions": result}
            if definition[0] == "get_command_status":
                command = c.execute("SELECT command_id,state,error FROM commands WHERE command_id=? AND device_id=? AND robot_id=?", (args.command_id, device_id, self.config.robot_id)).fetchone()
                if not command:
                    raise HTTPException(404, "该整机命令不存在")
                return dict(command)
        # No DB transaction is held across the shared control service's transaction.
        command_id = hashlib.sha256((self.config.robot_id + ":mcp:" + args.request_id).encode()).hexdigest()
        if definition[0] == "perform_action":
            result = self.app.state.submit_action(device_id, Execute(command_id=command_id, action_id=args.action_id,
                                                                       action_version=args.action_version, mode="published"), expected_robot=self.config.robot_id)
        else:
            result = self.app.state.submit_stop(device_id, Stop(command_id=command_id, behavior="disable_pwm"), expected_robot=self.config.robot_id)
        with self.host.db() as c:
            audit(c, "mcp." + definition[0], result["command_id"], self.config.robot_id)
        return {**result, "message": "状态以设备 ACK 为准，created/delivered 不代表已完成"}


def install(app, host):
    bridge = Bridge(app, host)
    app.state.mcp = bridge

    @app.get("/api/v1/admin/mcp")
    def status(_=Depends(host.admin_auth)):
        return bridge.status()

    @app.post("/api/v1/admin/mcp")
    async def save(body: Configuration, _=Depends(host.admin_auth)):
        validate_endpoint(body.endpoint.get_secret_value())
        with host.db() as c:
            if not c.execute("SELECT 1 FROM robot_boards WHERE robot_id=? AND role='main'", (body.robot_id,)).fetchone():
                raise HTTPException(409, "请先绑定整机主板")
            audit(c, "mcp.configured", body.robot_id, "enabled" if body.enabled else "disabled")
        bridge.save(body)
        await bridge.start()
        return bridge.status()

    @app.post("/api/v1/admin/mcp/disable")
    async def disable(_=Depends(host.admin_auth)):
        if bridge.config:
            config = bridge.config.model_copy(update={"enabled": False})
            bridge.save(config)
            await bridge.start()
            with host.db() as c:
                audit(c, "mcp.disabled", config.robot_id)
        return bridge.status()

"""Versioned robot/control extension. Existing OTA tables and identities stay intact."""
import asyncio
import json
import os
import sqlite3
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Literal

from fastapi import Depends, HTTPException, WebSocket, WebSocketDisconnect
from fastapi.responses import HTMLResponse
from pydantic import BaseModel, ConfigDict, Field, model_validator


ID = r"^[a-zA-Z0-9_-]{1,64}$"
LIVE = ("created", "delivered", "accepted", "running")
FINAL = ("completed", "rejected", "cancelled", "expired", "failed", "unknown")


class Strict(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)


class Robot(Strict):
    robot_id: str = Field(pattern=ID)
    name: str = Field(min_length=1, max_length=80)
    main_device_id: str | None = Field(default=None, pattern=ID)
    sub_device_id: str | None = Field(default=None, pattern=ID)


class Channel(Strict):
    channel: int = Field(ge=0, le=8)
    minimum: int = Field(ge=0, le=180)
    maximum: int = Field(ge=0, le=180)
    preset: int = Field(ge=0, le=180)
    ms_per_degree: int = Field(ge=1, le=1000)

    @model_validator(mode="after")
    def bounds(self):
        if not self.minimum <= self.preset <= self.maximum:
            raise ValueError("预设角必须在校准范围内")
        return self


class Calibration(Strict):
    version: str = Field(min_length=1, max_length=64)
    channels: list[Channel] = Field(min_length=1, max_length=9)

    @model_validator(mode="after")
    def unique(self):
        if len({x.channel for x in self.channels}) != len(self.channels):
            raise ValueError("校准通道重复")
        return self


class Capabilities(Strict):
    control_schema: Literal[1] | None = None
    servo_action: bool = False
    motor_timed: bool = False
    display_mode: Literal["sharingan_only", "switchable"] | None = None
    supports_expression_override: bool = False

    @model_validator(mode="after")
    def display(self):
        if self.display_mode == "sharingan_only" and self.supports_expression_override:
            raise ValueError("固定写轮眼模式不能声明表情切换能力")
        return self


class Link(Strict):
    uart_reachable: bool | None = None
    wifi_connected: bool | None = None
    ip_address: str | None = Field(default=None, max_length=45)


class Telemetry(Strict):
    schema_version: Literal[1] = 1
    control_session_id: str | None = Field(default=None, pattern=ID)
    capabilities: Capabilities
    wifi_connected: bool | None = None
    control_source: Literal["idle", "local", "cloud", "ota", "fault", "unknown"] = "unknown"
    calibration: Calibration | None = None
    subboard: Link | None = None
    resource_version: str | None = Field(default=None, max_length=64)
    firmware_sha: str | None = Field(default=None, pattern=r"^[a-f0-9]{64}$")


class Target(Strict):
    channel: int = Field(ge=0, le=8)
    angle: int = Field(ge=0, le=180)
    ms_per_degree: int = Field(ge=1, le=1000)


class Step(Strict):
    targets: list[Target] = Field(min_length=1, max_length=9)
    hold_ms: int = Field(default=0, ge=0, le=10000)

    @model_validator(mode="after")
    def unique(self):
        if len({x.channel for x in self.targets}) != len(self.targets):
            raise ValueError("同一步骤不能重复通道")
        return self


class ActionDraft(Strict):
    action_id: str = Field(pattern=ID)
    name: str = Field(min_length=1, max_length=80)
    description: str = Field(default="", max_length=1000)
    device_id: str = Field(pattern=ID)
    calibration_version: str = Field(min_length=1, max_length=64)
    steps: list[Step] = Field(min_length=1, max_length=20)
    end_behavior: Literal["hold_target", "return_preset", "return_commanded"] = "hold_target"


class Publish(Strict):
    physical_verified: Literal[True]


class Execute(Strict):
    command_id: str = Field(default_factory=lambda: uuid.uuid4().hex, pattern=ID)
    action_id: str = Field(pattern=ID)
    action_version: int = Field(ge=1)
    mode: Literal["trial", "published"] = "published"


class Motor(Strict):
    command_id: str = Field(default_factory=lambda: uuid.uuid4().hex, pattern=ID)
    a: int = Field(ge=-100, le=100)
    b: int = Field(ge=-100, le=100)
    duration_ms: int = Field(ge=1, le=2000)


class Stop(Strict):
    command_id: str = Field(default_factory=lambda: uuid.uuid4().hex, pattern=ID)
    behavior: Literal["disable_pwm", "wheels_zero", "return_preset"] = "disable_pwm"


class Ack(Strict):
    schema_version: Literal[1] = 1
    command_id: str = Field(pattern=ID)
    session_id: str = Field(pattern=ID)
    state: Literal["accepted", "running", "completed", "rejected", "cancelled", "failed"]
    error: str = Field(default="", max_length=200)


class Provider(Strict):
    kind: Literal["asr", "llm", "tts"]
    provider: str = Field(default="", max_length=80)
    model: str = Field(default="", max_length=120)
    voice: str = Field(default="", max_length=120)
    secret_env: str = Field(default="", pattern=r"^$|^WALI_PROVIDER_[A-Z0-9_]{1,64}$")


def migrate(c):
    c.executescript("""
    CREATE TABLE IF NOT EXISTS platform_schema(version INTEGER PRIMARY KEY,applied_at TEXT);
    INSERT OR IGNORE INTO platform_schema VALUES(1,strftime('%Y-%m-%dT%H:%M:%SZ','now'));
    CREATE TABLE IF NOT EXISTS robots(robot_id TEXT PRIMARY KEY,name TEXT NOT NULL,created_at TEXT);
    CREATE TABLE IF NOT EXISTS robot_boards(device_id TEXT PRIMARY KEY REFERENCES devices(device_id) ON DELETE CASCADE,
      robot_id TEXT REFERENCES robots(robot_id) ON DELETE CASCADE,role TEXT CHECK(role IN ('main','sub')),
      UNIQUE(robot_id,role));
    CREATE TABLE IF NOT EXISTS telemetry(device_id TEXT PRIMARY KEY REFERENCES devices(device_id) ON DELETE CASCADE,
      payload TEXT NOT NULL,updated REAL);
    CREATE TABLE IF NOT EXISTS calibrations(device_id TEXT REFERENCES devices(device_id) ON DELETE CASCADE,
      version TEXT,payload TEXT NOT NULL,created REAL,PRIMARY KEY(device_id,version));
    CREATE TABLE IF NOT EXISTS action_versions(action_id TEXT,version INTEGER,name TEXT,description TEXT,
      device_id TEXT REFERENCES devices(device_id) ON DELETE CASCADE,calibration_version TEXT,plan TEXT,
      state TEXT DEFAULT 'draft',physical_verified INTEGER DEFAULT 0,created REAL,PRIMARY KEY(action_id,version));
    CREATE TABLE IF NOT EXISTS control_sessions(id TEXT PRIMARY KEY,device_id TEXT REFERENCES devices(device_id) ON DELETE CASCADE,
      started REAL,last_seen REAL,closed REAL);
    CREATE UNIQUE INDEX IF NOT EXISTS one_control_session ON control_sessions(device_id) WHERE closed IS NULL;
    CREATE TABLE IF NOT EXISTS commands(command_id TEXT PRIMARY KEY,robot_id TEXT,device_id TEXT REFERENCES devices(device_id) ON DELETE CASCADE,
      session_id TEXT REFERENCES control_sessions(id) ON DELETE CASCADE,type TEXT,payload TEXT,state TEXT,
      created REAL,expires REAL,deadline REAL,updated REAL,attempts INTEGER DEFAULT 0,error TEXT DEFAULT '');
    CREATE UNIQUE INDEX IF NOT EXISTS one_motion ON commands(device_id)
      WHERE state IN ('created','delivered','accepted','running') AND type!='control.stop';
    CREATE UNIQUE INDEX IF NOT EXISTS one_stop ON commands(device_id)
      WHERE state IN ('created','delivered','accepted','running') AND type='control.stop';
    CREATE TABLE IF NOT EXISTS command_events(id INTEGER PRIMARY KEY,command_id TEXT REFERENCES commands(command_id) ON DELETE CASCADE,
      state TEXT,error TEXT,created REAL);
    CREATE TABLE IF NOT EXISTS audit(id INTEGER PRIMARY KEY,kind TEXT,target TEXT,detail TEXT,created REAL);
    CREATE TABLE IF NOT EXISTS provider_configs(kind TEXT PRIMARY KEY,payload TEXT,updated REAL);
    """)


def audit(c, kind, target, detail=""):
    c.execute("INSERT INTO audit(kind,target,detail,created) VALUES(?,?,?,?)", (kind, target, detail, time.time()))


def transition(c, command_id, state, error=""):
    stamp = time.time()
    c.execute("UPDATE commands SET state=?,error=?,updated=? WHERE command_id=?", (state, error, stamp, command_id))
    c.execute("INSERT INTO command_events(command_id,state,error,created) VALUES(?,?,?,?)", (command_id, state, error, stamp))


def reap(c):
    stamp = time.time()
    for row in c.execute("SELECT * FROM commands WHERE state IN ('created','delivered','accepted','running')").fetchall():
        if row["state"] in ("created", "delivered") and row["expires"] < stamp:
            transition(c, row["command_id"], "expired" if row["state"] == "created" else "unknown", "accept_timeout")
        elif row["deadline"] < stamp:
            transition(c, row["command_id"], "unknown", "execution_timeout")
    for row in c.execute("SELECT id FROM control_sessions WHERE closed IS NULL AND last_seen<?", (stamp - 10,)).fetchall():
        close_session(c, row["id"], "connection_timeout")


def close_session(c, session_id, reason):
    c.execute("UPDATE control_sessions SET closed=? WHERE id=? AND closed IS NULL", (time.time(), session_id))
    for row in c.execute("SELECT command_id FROM commands WHERE session_id=? AND state IN ('created','delivered','accepted','running')", (session_id,)).fetchall():
        transition(c, row["command_id"], "unknown", reason)


def recover(c):
    for row in c.execute("SELECT id FROM control_sessions WHERE closed IS NULL").fetchall():
        close_session(c, row["id"], "server_restarted")


def calibration(c, device_id, version=None):
    if version is None:
        telemetry = c.execute("SELECT payload FROM telemetry WHERE device_id=?", (device_id,)).fetchone()
        current = json.loads(telemetry[0]).get("calibration") if telemetry else None
        version = current["version"] if current else None
    row = c.execute("SELECT payload FROM calibrations WHERE device_id=? AND version=?", (device_id, version)).fetchone()
    if not row:
        raise HTTPException(409, "设备尚未上报所需校准快照")
    return json.loads(row[0])


def validate_plan(plan, snapshot):
    channels = {x["channel"]: x for x in snapshot["channels"]}
    duration, used = 0, set()
    for step in plan["steps"]:
        longest = 0
        for t in step["targets"]:
            ch = channels.get(t["channel"])
            if not ch or not ch["minimum"] <= t["angle"] <= ch["maximum"]:
                raise HTTPException(422, f"CH{t['channel']} 不在设备校准范围内")
            # Worst-case initial commanded angle; the board must still reject unlocated channels.
            travel = (ch["maximum"] - ch["minimum"]) * t["ms_per_degree"]
            if travel > 10000:
                raise HTTPException(422, f"CH{t['channel']} 缓动超过 10 秒")
            longest = max(longest, travel)
            used.add(t["channel"])
        duration += longest + step["hold_ms"]
    if plan["end_behavior"] != "hold_target":
        restore = max((channels[ch]["maximum"] - channels[ch]["minimum"]) * channels[ch]["ms_per_degree"] for ch in used)
        if restore > 10000:
            raise HTTPException(422, "结束姿态缓动超过 10 秒")
        duration += restore
    if duration > 30000:
        raise HTTPException(422, "动作保守总时长超过 30 秒，请减少步骤或提高速度")
    return duration


def install(app, host):
    db, admin_auth, device_auth = host.db, host.admin_auth, host.device_auth

    def device_view(c, row):
        item = {k: row[k] for k in row.keys() if k != "token_hash"}
        link = c.execute("SELECT robot_id,role FROM robot_boards WHERE device_id=?", (row["device_id"],)).fetchone()
        tele = c.execute("SELECT * FROM telemetry WHERE device_id=?", (row["device_id"],)).fetchone()
        control = c.execute("SELECT id,last_seen FROM control_sessions WHERE device_id=? AND closed IS NULL", (row["device_id"],)).fetchone()
        item.update(dict(link) if link else {"robot_id": None, "role": "main" if row["board"] == "wali-main-v1" else "sub"})
        item.update(cloud_connected=host.online(row), cloud_source="authenticated_ota_client", telemetry=json.loads(tele["payload"]) if tele else None,
                    telemetry_at=tele["updated"] if tele else None, telemetry_stale=not tele or time.time() - tele["updated"] > 90,
                    control_session=dict(control) if control else None)
        return item

    @app.get("/admin/platform/", response_class=HTMLResponse)
    def page():
        return (Path(__file__).parent / "platform.html").read_text(encoding="utf-8")

    @app.get("/api/v1/admin/platform")
    def overview(_=Depends(admin_auth)):
        with db() as c:
            reap(c)
            host.expire(c)
            return {"schema_version": 1, "updated_at": time.time(), "voice_status": "not_configured",
                    "mcp_status": app.state.mcp.status(),
                    "robots": [dict(r) for r in c.execute("SELECT * FROM robots ORDER BY created_at")],
                    "devices": [device_view(c, r) for r in c.execute("SELECT * FROM devices ORDER BY created_at")],
                    "commands": [dict(r) for r in c.execute("SELECT command_id,device_id,type,state,error,created,updated FROM commands ORDER BY created DESC LIMIT 50")]}

    @app.post("/api/v1/admin/devices/{device_id}/revoke")
    def revoke(device_id: str, _=Depends(admin_auth)):
        with db() as c:
            c.execute("BEGIN IMMEDIATE")
            host.expire(c)
            if c.execute("SELECT 1 FROM tasks WHERE device_id=? AND phase IN ('queued','waiting_idle','downloading','validating','rebooting','boot_check')", (device_id,)).fetchone():
                raise HTTPException(409, "OTA 进行中，请先完成或取消升级任务")
            if not c.execute("UPDATE devices SET token_hash=NULL,last_seen=NULL WHERE device_id=?", (device_id,)).rowcount:
                raise HTTPException(404, "设备不存在")
            for row in c.execute("SELECT id FROM control_sessions WHERE device_id=? AND closed IS NULL", (device_id,)).fetchall():
                close_session(c, row[0], "credential_revoked")
            audit(c, "device.revoked", device_id)
        return {"revoked": True, "device_id": device_id}

    @app.post("/api/v1/admin/robots")
    def save_robot(body: Robot, _=Depends(admin_auth)):
        with db() as c:
            c.execute("BEGIN IMMEDIATE")
            reap(c)
            ids = [x for x in (body.main_device_id, body.sub_device_id) if x]
            # Do not change ownership while a board is in motion or upgrading.
            affected = set(ids) | {r[0] for r in c.execute("SELECT device_id FROM robot_boards WHERE robot_id=?", (body.robot_id,))}
            for device_id in affected:
                if c.execute("SELECT 1 FROM commands WHERE device_id=? AND state IN ('created','delivered','accepted','running')", (device_id,)).fetchone() or c.execute("SELECT 1 FROM tasks WHERE device_id=? AND phase IN ('queued','waiting_idle','downloading','validating','rebooting','boot_check')", (device_id,)).fetchone():
                    raise HTTPException(409, "板卡存在活动任务，不能更改绑定")
            for role, device_id, board in (("main", body.main_device_id, "wali-main-v1"), ("sub", body.sub_device_id, "wali-eyes-v1")):
                if not device_id:
                    continue
                row = c.execute("SELECT board FROM devices WHERE device_id=?", (device_id,)).fetchone()
                if not row or row[0] != board:
                    raise HTTPException(422, f"{role} 板卡不存在或板型不匹配")
                bound = c.execute("SELECT robot_id FROM robot_boards WHERE device_id=?", (device_id,)).fetchone()
                if bound and bound[0] != body.robot_id:
                    raise HTTPException(409, "板卡已绑定其他整机，请先解除原绑定")
            c.execute("INSERT INTO robots VALUES(?,?,?) ON CONFLICT(robot_id) DO UPDATE SET name=excluded.name", (body.robot_id, body.name, host.now()))
            c.execute("DELETE FROM robot_boards WHERE robot_id=?", (body.robot_id,))
            for role, device_id in (("main", body.main_device_id), ("sub", body.sub_device_id)):
                if device_id:
                    c.execute("INSERT INTO robot_boards VALUES(?,?,?)", (device_id, body.robot_id, role))
            audit(c, "robot.saved", body.robot_id)
        return body.model_dump()

    @app.post("/api/v1/devices/{device_id}/telemetry")
    def telemetry(device_id: str, body: Telemetry, device=Depends(device_auth)):
        if device["board"] != "wali-main-v1" and (body.calibration or body.subboard or body.control_session_id or body.capabilities.servo_action or body.capabilities.motor_timed or body.capabilities.control_schema):
            raise HTTPException(422, "副板不接受主板执行器能力或身份代理")
        with db() as c:
            if body.control_session_id and not c.execute("SELECT 1 FROM control_sessions WHERE id=? AND device_id=? AND closed IS NULL AND last_seen>?", (body.control_session_id, device_id, time.time() - 10)).fetchone():
                raise HTTPException(409, "遥测控制会话无效，请使用当前连接的会话标识")
            if body.calibration:
                value = body.calibration.model_dump_json()
                previous = c.execute("SELECT payload FROM calibrations WHERE device_id=? AND version=?", (device_id, body.calibration.version)).fetchone()
                if previous and json.loads(previous[0]) != json.loads(value):
                    raise HTTPException(409, "校准版本内容不可覆盖，请使用新版本")
                c.execute("INSERT OR IGNORE INTO calibrations VALUES(?,?,?,?)", (device_id, body.calibration.version, value, time.time()))
            c.execute("INSERT OR REPLACE INTO telemetry VALUES(?,?,?)", (device_id, body.model_dump_json(), time.time()))
            c.execute("UPDATE devices SET last_seen=? WHERE device_id=?", (host.now(), device_id))
        return {"success": True}

    @app.get("/api/v1/admin/actions")
    def actions(_=Depends(admin_auth)):
        with db() as c:
            result = []
            for row in c.execute("SELECT * FROM action_versions ORDER BY action_id,version DESC"):
                item = dict(row)
                item["plan"] = json.loads(item["plan"])
                try:
                    current = calibration(c, row["device_id"])
                    item["needs_review"] = current["version"] != row["calibration_version"]
                    validate_plan(item["plan"], current)
                except HTTPException:
                    item["needs_review"] = True
                result.append(item)
            return result

    @app.post("/api/v1/admin/actions")
    def draft(body: ActionDraft, _=Depends(admin_auth)):
        with db() as c:
            c.execute("BEGIN IMMEDIATE")
            current = calibration(c, body.device_id)
            if current["version"] != body.calibration_version:
                raise HTTPException(409, "校准已变化，请重新读取设备快照")
            duration = validate_plan(body.model_dump(), current)
            version = c.execute("SELECT COALESCE(MAX(version),0)+1 FROM action_versions WHERE action_id=?", (body.action_id,)).fetchone()[0]
            plan = {"steps": [x.model_dump() for x in body.steps], "end_behavior": body.end_behavior, "max_duration_ms": duration}
            c.execute("INSERT INTO action_versions VALUES(?,?,?,?,?,?,?,'draft',0,?)", (body.action_id, version, body.name, body.description, body.device_id, body.calibration_version, json.dumps(plan), time.time()))
            audit(c, "action.draft", body.action_id, str(version))
        return {"action_id": body.action_id, "version": version, "state": "draft", "plan": plan}

    @app.post("/api/v1/admin/actions/{action_id}/{version}/publish")
    def publish(action_id: str, version: int, body: Publish, _=Depends(admin_auth)):
        with db() as c:
            c.execute("BEGIN IMMEDIATE")
            row = c.execute("SELECT * FROM action_versions WHERE action_id=? AND version=?", (action_id, version)).fetchone()
            if not row:
                raise HTTPException(404, "动作版本不存在")
            current = calibration(c, row["device_id"])
            if current["version"] != row["calibration_version"]:
                raise HTTPException(409, "校准已变化，需保存新版本并重新调试")
            validate_plan(json.loads(row["plan"]), current)
            c.execute("UPDATE action_versions SET state='published',physical_verified=1 WHERE action_id=? AND version=?", (action_id, version))
            audit(c, "action.published", action_id, str(version))
        return {"state": "published"}

    def prepare(c, device_id, stop=False):
        reap(c)
        host.expire(c)
        board = c.execute("SELECT * FROM devices WHERE device_id=?", (device_id,)).fetchone()
        if not board or board["board"] != "wali-main-v1":
            raise HTTPException(409, "仅主板可接收机械控制")
        binding = c.execute("SELECT robot_id FROM robot_boards WHERE device_id=? AND role='main'", (device_id,)).fetchone()
        session = c.execute("SELECT id FROM control_sessions WHERE device_id=? AND closed IS NULL AND last_seen>?", (device_id, time.time() - 10)).fetchone()
        if not binding or not session:
            raise HTTPException(409, "需要整机绑定和在线的独立控制连接")
        if stop:
            return binding[0], session[0], None
        if c.execute("SELECT 1 FROM commands WHERE device_id=? AND state IN ('created','delivered','accepted','running')", (device_id,)).fetchone():
            raise HTTPException(409, "设备已有活动控制命令")
        if c.execute("SELECT 1 FROM commands WHERE device_id=? AND session_id=? AND state='unknown'", (device_id, session[0])).fetchone():
            raise HTTPException(409, "当前会话存在结果未知命令，请先停止并重新建立控制连接")
        if c.execute("SELECT 1 FROM tasks WHERE device_id=? AND phase IN ('queued','waiting_idle','downloading','validating','rebooting','boot_check')", (device_id,)).fetchone():
            raise HTTPException(409, "OTA 任务进行中，机械控制已锁定")
        tele = c.execute("SELECT * FROM telemetry WHERE device_id=?", (device_id,)).fetchone()
        if not tele or time.time() - tele["updated"] > 90:
            raise HTTPException(409, "缺少新鲜的设备能力和控制来源上报")
        data = json.loads(tele["payload"])
        if data.get("control_session_id") != session[0]:
            raise HTTPException(409, "重连后必须重新上报当前控制会话的设备状态")
        if data["control_source"] != "idle" or data["capabilities"].get("control_schema") != 1:
            raise HTTPException(409, "设备忙、故障或尚未支持控制协议")
        return binding[0], session[0], data

    def existing(c, command_id, device_id, request):
        row = c.execute("SELECT * FROM commands WHERE command_id=?", (command_id,)).fetchone()
        if row:
            if row["device_id"] != device_id or json.loads(row["payload"])["request"] != request:
                raise HTTPException(409, "命令 ID 已用于其他请求")
            return {"command_id": command_id, "state": row["state"]}

    def enqueue(c, device_id, command_id, kind, payload, prepared, duration):
        robot_id, session_id, _ = prepared
        stamp = time.time()
        c.execute("INSERT INTO commands(command_id,robot_id,device_id,session_id,type,payload,state,created,expires,deadline,updated) VALUES(?,?,?,?,?,?,'created',?,?,?,?)",
                  (command_id, robot_id, device_id, session_id, kind, json.dumps(payload), stamp, stamp + 3, stamp + 3 + duration / 1000 + 5, stamp))
        transition(c, command_id, "created")
        audit(c, kind, command_id, device_id)
        return {"command_id": command_id, "state": "created"}

    @app.post("/api/v1/admin/devices/{device_id}/execute", status_code=202)
    def execute(device_id: str, body: Execute, _=Depends(admin_auth)):
        return submit_action(device_id, body)

    def submit_action(device_id: str, body: Execute, expected_robot=None):
        with db() as c:
            c.execute("BEGIN IMMEDIATE")
            if expected_robot and not c.execute("SELECT 1 FROM robot_boards WHERE robot_id=? AND device_id=? AND role='main'", (expected_robot, device_id)).fetchone():
                raise HTTPException(409, "整机绑定已变化")
            previous = existing(c, body.command_id, device_id, body.model_dump())
            if previous:
                return previous
            prepared = prepare(c, device_id)
            if not prepared[2]["capabilities"]["servo_action"]:
                raise HTTPException(409, "设备未声明动作执行能力")
            row = c.execute("SELECT * FROM action_versions WHERE action_id=? AND version=? AND device_id=?", (body.action_id, body.action_version, device_id)).fetchone()
            if not row or (body.mode == "published" and row["state"] != "published"):
                raise HTTPException(409, "动作不存在、目标设备不匹配或未发布")
            snap = calibration(c, device_id)
            if snap["version"] != row["calibration_version"]:
                raise HTTPException(409, "校准版本已变化，动作需复核")
            plan = json.loads(row["plan"])
            duration = validate_plan(plan, snap)
            return enqueue(c, device_id, body.command_id, "action.execute", {"request": body.model_dump(), "plan": plan, "calibration_version": snap["version"]}, prepared, duration)

    @app.post("/api/v1/admin/devices/{device_id}/motor", status_code=202)
    def motor(device_id: str, body: Motor, _=Depends(admin_auth)):
        with db() as c:
            c.execute("BEGIN IMMEDIATE")
            previous = existing(c, body.command_id, device_id, body.model_dump())
            if previous:
                return previous
            prepared = prepare(c, device_id)
            if not prepared[2]["capabilities"]["motor_timed"]:
                raise HTTPException(409, "设备未声明限时电机能力及本地看门狗")
            return enqueue(c, device_id, body.command_id, "motor.timed", {"request": body.model_dump(), "a": body.a, "b": body.b, "duration_ms": body.duration_ms, "watchdog_ms": 2000, "reverse_zero_ms": 100}, prepared, body.duration_ms)

    @app.post("/api/v1/admin/devices/{device_id}/stop", status_code=202)
    def stop(device_id: str, body: Stop, _=Depends(admin_auth)):
        return submit_stop(device_id, body)

    def submit_stop(device_id: str, body: Stop, expected_robot=None):
        with db() as c:
            c.execute("BEGIN IMMEDIATE")
            if expected_robot and not c.execute("SELECT 1 FROM robot_boards WHERE robot_id=? AND device_id=? AND role='main'", (expected_robot, device_id)).fetchone():
                raise HTTPException(409, "整机绑定已变化")
            previous = existing(c, body.command_id, device_id, body.model_dump())
            if previous:
                return previous
            prepared = prepare(c, device_id, stop=True)
            if body.behavior == "return_preset":
                tele = c.execute("SELECT payload,updated FROM telemetry WHERE device_id=?", (device_id,)).fetchone()
                data = json.loads(tele["payload"]) if tele else {}
                if not tele or time.time() - tele["updated"] > 90 or data.get("control_session_id") != prepared[1] or not data.get("capabilities", {}).get("servo_action") or data.get("control_source") not in ("idle", "cloud"):
                    raise HTTPException(409, "回预设需要当前会话可控的舵机能力与状态")
                if c.execute("SELECT 1 FROM tasks WHERE device_id=? AND phase IN ('queued','waiting_idle','downloading','validating','rebooting','boot_check')", (device_id,)).fetchone():
                    raise HTTPException(409, "升级期间禁止回预设运动")
                snap = calibration(c, device_id)
                if any((ch["maximum"] - ch["minimum"]) * ch["ms_per_degree"] > 10000 for ch in snap["channels"]):
                    raise HTTPException(409, "回预设保守时长超过单路 10 秒限制")
            if c.execute("SELECT 1 FROM commands WHERE device_id=? AND type='control.stop' AND state IN ('created','delivered','accepted','running')", (device_id,)).fetchone():
                raise HTTPException(409, "停止命令已在等待设备确认")
            target_type = "motor.timed" if body.behavior == "wheels_zero" else None
            targets = [r[0] for r in c.execute("SELECT command_id FROM commands WHERE device_id=? AND type!='control.stop' AND state IN ('created','delivered','accepted','running','unknown') AND session_id=? AND (? IS NULL OR type=?)", (device_id, prepared[1], target_type, target_type))]
            return enqueue(c, device_id, body.command_id, "control.stop", {"request": body.model_dump(), "behavior": body.behavior, "target_commands": targets, "wheels_zero": True}, prepared, 10000)

    # Internal services share every gate with administrator requests.
    app.state.submit_action = submit_action
    app.state.submit_stop = submit_stop

    @app.get("/api/v1/admin/commands/{command_id}")
    def command_detail(command_id: str, _=Depends(admin_auth)):
        with db() as c:
            reap(c)
            row = c.execute("SELECT * FROM commands WHERE command_id=?", (command_id,)).fetchone()
            if not row:
                raise HTTPException(404, "命令不存在")
            result = dict(row)
            result["payload"] = json.loads(result["payload"])
            result["events"] = [dict(r) for r in c.execute("SELECT * FROM command_events WHERE command_id=? ORDER BY id", (command_id,))]
            return result

    @app.get("/api/v1/admin/audit")
    def audit_list(limit: int = 100, _=Depends(admin_auth)):
        with db() as c:
            return [dict(r) for r in c.execute("SELECT * FROM audit ORDER BY id DESC LIMIT ?", (max(1, min(limit, 200)),))]

    @app.get("/api/v1/admin/providers")
    def providers(_=Depends(admin_auth)):
        with db() as c:
            saved = {r["kind"]: json.loads(r["payload"]) for r in c.execute("SELECT * FROM provider_configs")}
        return {"voice_status": "not_integrated", "items": [{**saved.get(k, {"kind": k}), "secret_configured": bool(os.environ.get(saved.get(k, {}).get("secret_env", "")))} for k in ("asr", "llm", "tts")]}

    @app.post("/api/v1/admin/providers")
    def save_provider(body: Provider, _=Depends(admin_auth)):
        with db() as c:
            c.execute("INSERT OR REPLACE INTO provider_configs VALUES(?,?,?)", (body.kind, body.model_dump_json(), time.time()))
            audit(c, "provider.saved", body.kind)
        return {"saved": True, "voice_status": "not_integrated"}

    @app.websocket("/api/v1/devices/{device_id}/control")
    async def control(ws: WebSocket, device_id: str):
        # Credentials are only accepted in the Authorization header, never the URL.
        try:
            device = device_auth(ws)
            if device["board"] != "wali-main-v1":
                raise HTTPException(403, "副板不接机械控制通道")
            with db() as c:
                c.execute("BEGIN IMMEDIATE")
                reap(c)
                if c.execute("SELECT 1 FROM control_sessions WHERE device_id=? AND closed IS NULL", (device_id,)).fetchone():
                    raise HTTPException(409, "控制会话已存在")
                session_id = uuid.uuid4().hex
                c.execute("INSERT INTO control_sessions VALUES(?,?,?,?,NULL)", (session_id, device_id, time.time(), time.time()))
        except HTTPException:
            await ws.close(code=1008)
            return
        except sqlite3.IntegrityError:
            await ws.close(code=1008)
            return
        try:
            await ws.accept()
            await ws.send_json({"type": "control.hello", "schema_version": 1, "session_id": session_id, "heartbeat_seconds": 2, "watchdog_ms": 2000})
            while True:
                outgoing = []
                with db() as c:
                    c.execute("BEGIN IMMEDIATE")
                    reap(c)
                    valid = c.execute("SELECT 1 FROM devices WHERE device_id=? AND token_hash=?", (device_id, device["token_hash"])).fetchone()
                    active = c.execute("SELECT 1 FROM control_sessions WHERE id=? AND closed IS NULL", (session_id,)).fetchone()
                    if not valid or not active:
                        break
                    stamp = time.time()
                    for row in c.execute("SELECT * FROM commands WHERE session_id=? AND state IN ('created','delivered') AND expires>? AND attempts<3 AND (attempts=0 OR updated<?) ORDER BY type='control.stop' DESC,created", (session_id, stamp, stamp - .75)).fetchall():
                        # A stop suppresses unsent movement even before its ACK arrives.
                        if row["type"] != "control.stop" and c.execute("SELECT 1 FROM commands WHERE session_id=? AND type='control.stop' AND state IN ('created','delivered','accepted','running')", (session_id,)).fetchone():
                            continue
                        transition(c, row["command_id"], "delivered")
                        c.execute("UPDATE commands SET attempts=attempts+1 WHERE command_id=?", (row["command_id"],))
                        payload = json.loads(row["payload"])
                        payload.pop("request", None)
                        outgoing.append({"schema_version": 1, "command_id": row["command_id"], "robot_id": row["robot_id"], "device_id": device_id, "session_id": session_id, "type": row["type"],
                                         "created_at": datetime.fromtimestamp(row["created"], timezone.utc).isoformat(), "expires_at": datetime.fromtimestamp(row["expires"], timezone.utc).isoformat(), "reply_id": None, "payload": payload})
                for message in outgoing:
                    await ws.send_json(message)
                try:
                    raw = await asyncio.wait_for(ws.receive_text(), timeout=.2)
                except asyncio.TimeoutError:
                    continue
                if len(raw) > 8192:
                    await ws.close(code=1009)
                    break
                try:
                    message = json.loads(raw)
                    if message == {"type": "ping", "session_id": session_id}:
                        with db() as c:
                            c.execute("UPDATE control_sessions SET last_seen=? WHERE id=? AND closed IS NULL", (time.time(), session_id))
                        await ws.send_json({"type": "pong", "session_id": session_id})
                        continue
                    ack = Ack.model_validate(message)
                    with db() as c:
                        c.execute("BEGIN IMMEDIATE")
                        reap(c)
                        row = c.execute("SELECT * FROM commands WHERE command_id=? AND device_id=? AND session_id=?", (ack.command_id, device_id, session_id)).fetchone()
                        if ack.session_id != session_id or not row:
                            raise ValueError("旧会话或命令不存在")
                        transitions = {"delivered": {"accepted", "rejected", "failed"}, "accepted": {"running", "cancelled", "failed"}, "running": {"completed", "cancelled", "failed"}}
                        if row["state"] != ack.state:
                            if ack.state not in transitions.get(row["state"], set()):
                                raise ValueError("非法命令状态变化")
                            transition(c, ack.command_id, ack.state, ack.error)
                            if row["type"] == "control.stop" and ack.state == "completed":
                                for target in json.loads(row["payload"])["target_commands"]:
                                    prior = c.execute("SELECT state FROM commands WHERE command_id=?", (target,)).fetchone()
                                    if prior and prior[0] in (*LIVE, "unknown"):
                                        transition(c, target, "cancelled", "device_confirmed_stop")
                        c.execute("UPDATE control_sessions SET last_seen=? WHERE id=? AND closed IS NULL", (time.time(), session_id))
                    await ws.send_json({"type": "ack.received", "command_id": ack.command_id, "state": ack.state})
                except (ValueError, TypeError):
                    await ws.send_json({"type": "protocol.error", "error": "invalid_ack_or_session"})
        except WebSocketDisconnect:
            pass
        finally:
            with db() as c:
                close_session(c, session_id, "connection_closed")
            try:
                await ws.close(code=1001)
            except (RuntimeError, WebSocketDisconnect):
                pass


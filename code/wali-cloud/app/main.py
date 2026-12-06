import hashlib
import hmac
import json
import os
import secrets
import sqlite3
import time
import uuid
from contextlib import contextmanager, asynccontextmanager
from datetime import datetime, timezone
from pathlib import Path

from fastapi import FastAPI, HTTPException, Request, UploadFile, File, Form, Depends
from fastapi.responses import HTMLResponse, JSONResponse, FileResponse, RedirectResponse
from pydantic import BaseModel, Field
from image import BOARDS, inspect_image, version_tuple
import control
import xiaozhi_mcp

ROOT = Path(os.environ.get("WALI_ROOT", "/opt/wali-cloud"))
DB_PATH = ROOT / "data/wali.db"
PUBLIC_URL = os.environ.get("WALI_PUBLIC_URL", "https://api.hdlbot.cn").rstrip("/")
SECURE = os.environ.get("WALI_COOKIE_SECURE", "1") == "1"
ACTIVE = ("queued", "waiting_idle", "downloading", "validating", "rebooting", "boot_check")
TERMINAL = ("success", "failed", "cancelled", "expired")
@asynccontextmanager
async def lifespan(_app):
    init_db()
    with db() as c:
        control.recover(c)
    await _app.state.mcp.start()
    try:
        yield
    finally:
        await _app.state.mcp.close()


app = FastAPI(title="Wali Cloud", version="0.4.0", lifespan=lifespan)


@contextmanager
def db():
    conn = sqlite3.connect(DB_PATH, timeout=15)
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA foreign_keys=ON")
    try:
        yield conn
        conn.commit()
    except BaseException:
        conn.rollback()
        raise
    finally:
        conn.close()


def now():
    return datetime.now(timezone.utc).isoformat()


def digest(value):
    return hashlib.sha256(value.encode()).hexdigest()


def password_hash(password, salt=None):
    salt = salt or secrets.token_hex(16)
    return salt + ":" + hashlib.scrypt(password.encode(), salt=bytes.fromhex(salt),
                                     n=16384, r=8, p=1).hex()


def init_db():
    DB_PATH.parent.mkdir(parents=True, exist_ok=True)
    (ROOT / "ota/releases").mkdir(parents=True, exist_ok=True)
    with db() as c:
        c.execute("PRAGMA journal_mode=WAL")
        c.execute("""CREATE TABLE IF NOT EXISTS devices(device_id TEXT PRIMARY KEY,
          name TEXT,device_type TEXT,firmware_version TEXT,ip_address TEXT,
          last_seen TEXT,created_at TEXT)""")
        columns = {r[1] for r in c.execute("PRAGMA table_info(devices)")}
        for name, sqltype in [("board", "TEXT"), ("token_hash", "TEXT"), ("elf_sha", "TEXT"),
                              ("protocol", "INTEGER DEFAULT 0"), ("config_schema", "INTEGER DEFAULT 0")]:
            if name not in columns:
                c.execute(f"ALTER TABLE devices ADD COLUMN {name} {sqltype}")
        c.executescript("""
        CREATE TABLE IF NOT EXISTS admin(username TEXT PRIMARY KEY,password TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS sessions(id TEXT PRIMARY KEY,csrf TEXT,expires REAL);
        CREATE TABLE IF NOT EXISTS login_limits(client TEXT PRIMARY KEY,attempts INTEGER,until REAL);
        CREATE TABLE IF NOT EXISTS releases(id TEXT PRIMARY KEY,metadata TEXT NOT NULL,notes TEXT,created_at TEXT);
        CREATE TABLE IF NOT EXISTS tasks(id TEXT PRIMARY KEY,device_id TEXT REFERENCES devices(device_id),
          release_id TEXT REFERENCES releases(id),phase TEXT,percent INTEGER DEFAULT 0,error TEXT DEFAULT '',
          created REAL,claimed REAL,updated REAL,deadline REAL);
        CREATE UNIQUE INDEX IF NOT EXISTS one_active_task ON tasks(device_id)
          WHERE phase IN ('queued','waiting_idle','downloading','validating','rebooting','boot_check');
        CREATE TABLE IF NOT EXISTS task_events(id INTEGER PRIMARY KEY,task_id TEXT REFERENCES tasks(id),
          phase TEXT,percent INTEGER,error TEXT,created REAL);
        """)
        control.migrate(c)


@app.middleware("http")
async def security(request, call_next):
    if request.headers.get("content-length", "0").isdigit() and int(request.headers.get("content-length", "0")) > 5 * 1024 * 1024:
        return JSONResponse({"detail": "上传过大"}, status_code=413)
    response = await call_next(request)
    response.headers["X-Content-Type-Options"] = "nosniff"
    response.headers["X-Frame-Options"] = "DENY"
    response.headers["Referrer-Policy"] = "same-origin"
    if "/download" not in request.url.path:
        response.headers["Cache-Control"] = "no-store"
    return response


def admin_auth(request: Request):
    with db() as c:
        row = c.execute("SELECT * FROM sessions WHERE id=? AND expires>?",
                        (digest(request.cookies.get("wali_session", "")), time.time())).fetchone()
    if not row:
        raise HTTPException(401, "请登录")
    if request.method != "GET" and not hmac.compare_digest(request.headers.get("X-CSRF-Token", ""), row["csrf"]):
        raise HTTPException(403, "CSRF 校验失败")
    return dict(row)


def device_auth(request: Request):
    auth = request.headers.get("Authorization", "")
    if not auth.startswith("Bearer ") or len(auth) > 200:
        raise HTTPException(401, "缺少设备认证")
    with db() as c:
        row = c.execute("SELECT * FROM devices WHERE token_hash=?", (digest(auth[7:]),)).fetchone()
    if not row:
        raise HTTPException(401, "设备认证失败")
    expected = request.path_params.get("device_id")
    if expected and expected != row["device_id"]:
        raise HTTPException(403, "设备不匹配")
    return dict(row)


class Login(BaseModel):
    username: str = Field(max_length=64)
    password: str = Field(max_length=128)


@app.post("/api/v1/admin/login")
def login(body: Login, request: Request):
    if request.headers.get("Origin") and request.headers["Origin"] != PUBLIC_URL:
        raise HTTPException(403, "来源不匹配")
    client = request.client.host
    with db() as c:
        limit = c.execute("SELECT * FROM login_limits WHERE client=?", (client,)).fetchone()
        if limit and limit["attempts"] >= 10 and limit["until"] > time.time():
            raise HTTPException(429, "请稍后再试")
        row = c.execute("SELECT * FROM admin WHERE username=?", (body.username,)).fetchone()
        valid = row and hmac.compare_digest(password_hash(body.password, row["password"].split(":")[0]), row["password"])
        if not valid:
            count = limit["attempts"] + 1 if limit and limit["until"] > time.time() else 1
            c.execute("INSERT OR REPLACE INTO login_limits VALUES(?,?,?)", (client, count, time.time() + 900))
        else:
            c.execute("DELETE FROM login_limits WHERE client=?", (client,))
            c.execute("DELETE FROM sessions WHERE expires<?", (time.time(),))
            token, csrf = secrets.token_urlsafe(32), secrets.token_urlsafe(32)
            c.execute("INSERT INTO sessions VALUES(?,?,?)", (digest(token), csrf, time.time() + 8 * 3600))
    if not valid:
        raise HTTPException(401, "账号或密码错误")
    response = JSONResponse({"csrf": csrf})
    response.set_cookie("wali_session", token, secure=SECURE, httponly=True, samesite="strict", max_age=28800)
    return response


@app.get("/api/v1/admin/session")
def session(session=Depends(admin_auth)):
    return {"csrf": session["csrf"]}


@app.post("/api/v1/admin/logout")
def logout(session=Depends(admin_auth)):
    with db() as c:
        c.execute("DELETE FROM sessions WHERE id=?", (session["id"],))
    response = JSONResponse({"success": True})
    response.delete_cookie("wali_session")
    return response


class ChangePassword(BaseModel):
    current_password: str = Field(max_length=128)
    new_password: str = Field(min_length=12, max_length=128)


@app.post("/api/v1/admin/password")
def change_password(body: ChangePassword, session=Depends(admin_auth)):
    with db() as c:
        row = c.execute("SELECT * FROM admin LIMIT 1").fetchone()
        if not row or not hmac.compare_digest(password_hash(body.current_password, row["password"].split(":")[0]), row["password"]):
            raise HTTPException(403, "当前密码错误")
        c.execute("UPDATE admin SET password=? WHERE username=?", (password_hash(body.new_password), row["username"]))
        c.execute("DELETE FROM sessions")
    response = JSONResponse({"success": True, "message": "密码已更换，请重新登录"})
    response.delete_cookie("wali_session")
    return response


@app.get("/admin/", response_class=HTMLResponse)
def page():
    return (Path(__file__).parent / "admin.html").read_text(encoding="utf-8")


@app.get("/")
def root():
    return {"service": "Wali Cloud", "version": "0.4.0", "status": "running"}


@app.get("/health")
def health():
    return {"status": "ok", "time": now()}


class Register(BaseModel):
    device_id: str = Field(pattern=r"^[a-zA-Z0-9_-]{1,64}$")
    name: str | None = Field(default=None, max_length=80)
    device_type: str
    firmware_version: str | None = None
    board: str
    elf_sha: str = Field(pattern=r"^[a-f0-9]{64}$")
    protocol: int = 1
    config_schema: int = 1


@app.post("/api/v1/devices/register")
def register(body: Register, device=Depends(device_auth)):
    if body.device_id != device["device_id"] or body.board != device["board"] or body.device_type != device["device_type"]:
        raise HTTPException(403, "设备身份不匹配")
    if body.protocol != 1 or body.config_schema != 1:
        raise HTTPException(422, "不支持的协议")
    with db() as c:
        c.execute("UPDATE devices SET name=COALESCE(?,name),firmware_version=?,elf_sha=?,protocol=?,config_schema=?,last_seen=? WHERE device_id=?",
                  (body.name, body.firmware_version, body.elf_sha, body.protocol, body.config_schema, now(), body.device_id))
    return {"success": True, "device_id": body.device_id}


class Heartbeat(BaseModel):
    firmware_version: str | None = Field(default=None, max_length=32)
    ip_address: str | None = Field(default=None, max_length=45)
    elf_sha: str | None = Field(default=None, pattern=r"^[a-f0-9]{64}$")


class Provision(BaseModel):
    device_id: str = Field(pattern=r"^[a-zA-Z0-9_-]{1,64}$")
    board: str
    name: str = Field(max_length=80)


@app.post("/api/v1/admin/devices")
def provision(body: Provision, session=Depends(admin_auth)):
    if body.board not in BOARDS:
        raise HTTPException(422, "未知板型")
    token = secrets.token_urlsafe(32)
    with db() as c:
        row = c.execute("SELECT * FROM devices WHERE device_id=?", (body.device_id,)).fetchone()
        if row and row["token_hash"]:
            raise HTTPException(409, "设备已配置，不能覆盖身份")
        if row and row["board"] and row["board"] != body.board:
            raise HTTPException(409, "已存在的板卡不能改变板型，请使用独立设备 ID")
        c.execute("INSERT INTO devices(device_id,name,device_type,board,token_hash,created_at) VALUES(?,?,?,?,?,?) ON CONFLICT(device_id) DO UPDATE SET name=excluded.name,device_type=excluded.device_type,board=excluded.board,token_hash=excluded.token_hash,last_seen=NULL",
                  (body.device_id, body.name, BOARDS[body.board][2], body.board, digest(token), now()))
        control.audit(c, "device.provisioned", body.device_id)
    return {"device_id": body.device_id, "board": body.board, "url": PUBLIC_URL, "token": token}


@app.post("/api/v1/devices/{device_id}/heartbeat")
def heartbeat(device_id: str, body: Heartbeat, device=Depends(device_auth)):
    with db() as c:
        c.execute("UPDATE devices SET last_seen=?,firmware_version=COALESCE(?,firmware_version),ip_address=COALESCE(?,ip_address),elf_sha=COALESCE(?,elf_sha) WHERE device_id=?",
                  (now(), body.firmware_version, body.ip_address, body.elf_sha, device_id))
    return {"success": True, "device_id": device_id}


def online(device):
    try:
        return time.time() - datetime.fromisoformat(device["last_seen"]).timestamp() <= 90
    except (ValueError, TypeError):
        return False


def expire(c):
    stamp = time.time()
    for row in c.execute("SELECT id,phase FROM tasks WHERE (phase='queued' AND created<?) OR (phase='waiting_idle' AND deadline<?)", (stamp-300, stamp)).fetchall():
        phase = "expired" if row["phase"] == "queued" else "failed"
        error = "未及时领取任务" if phase == "expired" else "idle_timeout"
        c.execute("UPDATE tasks SET phase=?,error=?,updated=? WHERE id=?", (phase, error, stamp, row["id"]))
        c.execute("INSERT INTO task_events(task_id,phase,percent,error,created) VALUES(?,?,0,?,?)", (row["id"], phase, error, stamp))


def task_view(row):
    value = dict(row)
    value["result_pending"] = value["phase"] in ("rebooting", "boot_check", "downloading", "validating") and time.time() - value["updated"] > 90
    return value


@app.get("/api/v1/devices")
@app.get("/api/v1/admin/devices")
def devices(q: str = "", session=Depends(admin_auth)):
    with db() as c:
        expire(c)
        result = []
        for row in c.execute("SELECT * FROM devices ORDER BY last_seen DESC"):
            if q.casefold() not in (row["device_id"] + " " + (row["name"] or "")).casefold():
                continue
            item = {k: row[k] for k in row.keys() if k != "token_hash"}
            item["status"] = "online" if online(row) else "offline"
            task = c.execute("SELECT * FROM tasks WHERE device_id=? ORDER BY created DESC LIMIT 1", (row["device_id"],)).fetchone()
            item["task"] = task_view(task) if task else None
            result.append(item)
        return result


@app.get("/api/v1/devices/{device_id}")
def get_device(device_id: str, device=Depends(device_auth)):
    return {k: v for k, v in device.items() if k != "token_hash"}


@app.get("/api/v1/devices/{device_id}/config")
def config(device_id: str, device=Depends(device_auth)):
    return {"device_id": device_id, "heartbeat_interval": 30, "ota_check_interval": 10, "cloud_enabled": True}


@app.get("/api/v1/ota/check")
def check(device_type: str, current_version: str, device=Depends(device_auth)):
    return {"device_type": device_type, "current_version": current_version, "update_available": False,
            "latest_version": current_version, "download_url": None}


@app.post("/api/v1/admin/firmwares")
async def upload(board: str = Form(...), notes: str = Form(""), file: UploadFile = File(...), session=Depends(admin_auth)):
    data = await file.read(0x3F0000 + 1)
    await file.close()
    if len(notes) > 2000:
        raise HTTPException(422, "说明过长")
    try:
        metadata = inspect_image(data, board)
    except (ValueError, UnicodeError) as exc:
        raise HTTPException(422, str(exc))
    release_id = uuid.uuid4().hex
    directory = ROOT / "ota/releases" / release_id
    directory.mkdir()
    try:
        (directory / "firmware.bin").write_bytes(data)
        (directory / "metadata.json").write_text(json.dumps(metadata, ensure_ascii=False), encoding="utf-8")
        with db() as c:
            c.execute("INSERT INTO releases VALUES(?,?,?,?)", (release_id, json.dumps(metadata), notes, now()))
    except BaseException:
        for p in directory.iterdir():
            p.unlink()
        directory.rmdir()
        raise
    return {"id": release_id, **metadata, "notes": notes}


@app.get("/api/v1/admin/firmwares")
def releases(session=Depends(admin_auth)):
    with db() as c:
        return [{"id": r["id"], **json.loads(r["metadata"]), "notes": r["notes"], "created_at": r["created_at"]}
                for r in c.execute("SELECT * FROM releases ORDER BY created_at DESC")]


class CreateTask(BaseModel):
    device_id: str
    release_id: str
    confirm_downgrade: bool = False


@app.post("/api/v1/admin/ota/tasks")
def create_task(body: CreateTask, session=Depends(admin_auth)):
    with db() as c:
        c.execute("BEGIN IMMEDIATE")
        expire(c)
        device = c.execute("SELECT * FROM devices WHERE device_id=?", (body.device_id,)).fetchone()
        release = c.execute("SELECT * FROM releases WHERE id=?", (body.release_id,)).fetchone()
        if not device or not release:
            raise HTTPException(404, "设备或固件不存在")
        metadata = json.loads(release["metadata"])
        if not online(device):
            raise HTTPException(409, "设备已离线")
        if device["board"] != metadata["board"] or device["protocol"] != 1 or device["config_schema"] != 1:
            raise HTTPException(409, "板型、协议或配置不兼容")
        try:
            lower = version_tuple(metadata["version"]) < version_tuple(device["firmware_version"])
        except (ValueError, AttributeError):
            raise HTTPException(409, "设备当前版本不可比较")
        if lower and not body.confirm_downgrade:
            raise HTTPException(409, "需要明确确认降级")
        task_id, stamp = uuid.uuid4().hex, time.time()
        try:
            c.execute("INSERT INTO tasks(id,device_id,release_id,phase,created,updated) VALUES(?,?,?,'queued',?,?)",
                      (task_id, body.device_id, body.release_id, stamp, stamp))
        except sqlite3.IntegrityError:
            raise HTTPException(409, "设备已有活动任务")
        c.execute("INSERT INTO task_events(task_id,phase,percent,error,created) VALUES(?,'queued',0,'',?)", (task_id, stamp))
        control.audit(c, "ota.created", task_id, body.device_id)
    return {"task_id": task_id}


@app.get("/api/v1/admin/ota/tasks/{task_id}")
def task_status(task_id: str, session=Depends(admin_auth)):
    with db() as c:
        expire(c)
        row = c.execute("SELECT * FROM tasks WHERE id=?", (task_id,)).fetchone()
        if not row:
            raise HTTPException(404, "任务不存在")
        return {**task_view(row), "events": [dict(r) for r in c.execute("SELECT * FROM task_events WHERE task_id=? ORDER BY id", (task_id,))]}


@app.post("/api/v1/admin/ota/tasks/{task_id}/cancel")
def cancel(task_id: str, session=Depends(admin_auth)):
    with db() as c:
        if c.execute("UPDATE tasks SET phase='cancelled',updated=? WHERE id=? AND phase IN ('queued','waiting_idle')", (time.time(), task_id)).rowcount != 1:
            raise HTTPException(409, "任务已开始或不存在，不能取消")
        c.execute("INSERT INTO task_events(task_id,phase,percent,error,created) VALUES(?,'cancelled',0,'',?)", (task_id, time.time()))
    return {"success": True}


@app.get("/api/v1/devices/{device_id}/ota/task")
def claim(device_id: str, device=Depends(device_auth)):
    with db() as c:
        c.execute("BEGIN IMMEDIATE")
        expire(c)
        row = c.execute("SELECT * FROM tasks WHERE device_id=? AND phase IN ('queued','waiting_idle','downloading','validating','rebooting','boot_check')", (device_id,)).fetchone()
        if not row:
            return {"task": None}
        if row["phase"] == "queued":
            c.execute("UPDATE tasks SET phase='waiting_idle',claimed=?,updated=?,deadline=? WHERE id=?", (time.time(), time.time(), time.time() + 300, row["id"]))
            c.execute("INSERT INTO task_events(task_id,phase,percent,error,created) VALUES(?,'waiting_idle',0,'',?)", (row["id"], time.time()))
            row = c.execute("SELECT * FROM tasks WHERE id=?", (row["id"],)).fetchone()
        meta = json.loads(c.execute("SELECT metadata FROM releases WHERE id=?", (row["release_id"],)).fetchone()[0])
        return {"task": {**dict(row), **meta, "task_id": row["id"],
                          "download_url": PUBLIC_URL + "/api/v1/ota/firmwares/" + row["release_id"] + "/download"}}


class Report(BaseModel):
    phase: str
    percent: int = Field(default=0, ge=0, le=100)
    error: str = Field(default="", max_length=200)
    elf_sha: str | None = None
    firmware_version: str | None = None


@app.post("/api/v1/devices/{device_id}/ota/tasks/{task_id}/status")
def report(device_id: str, task_id: str, body: Report, device=Depends(device_auth)):
    with db() as c:
        c.execute("BEGIN IMMEDIATE")
        expire(c)
        row = c.execute("SELECT * FROM tasks WHERE id=? AND device_id=?", (task_id, device_id)).fetchone()
        if not row:
            raise HTTPException(404, "任务不存在")
        if row["phase"] in TERMINAL:
            if row["phase"] == body.phase:
                return {"success": True}
            raise HTTPException(409, "任务已结束")
        transitions = {"waiting_idle": {"downloading", "failed"}, "downloading": {"validating", "failed"},
                       "validating": {"rebooting", "failed"}, "rebooting": {"boot_check", "success", "failed"},
                       "boot_check": {"success", "failed"}}
        if body.phase != row["phase"] and body.phase not in transitions.get(row["phase"], set()):
            raise HTTPException(409, "非法阶段变更")
        if body.phase == "downloading" and row["phase"] == "waiting_idle" and row["deadline"] < time.time():
            raise HTTPException(409, "准备时间已超时")
        if body.phase == "downloading" and row["phase"] == "waiting_idle":
            control.reap(c)
            if c.execute("SELECT 1 FROM commands WHERE device_id=? AND (state IN ('created','delivered','accepted','running') OR (state='unknown' AND session_id IN (SELECT id FROM control_sessions WHERE closed IS NULL)))", (device_id,)).fetchone():
                raise HTTPException(409, "机械任务尚未结束或停止结果待确认，请等待后再准备升级")
        if body.phase == "success":
            meta = json.loads(c.execute("SELECT metadata FROM releases WHERE id=?", (row["release_id"],)).fetchone()[0])
            if body.elf_sha != meta["elf_sha"] or body.firmware_version != meta["version"]:
                raise HTTPException(409, "启动固件身份不匹配")
        if body.phase == row["phase"] and body.percent < row["percent"]:
            raise HTTPException(409, "进度不能倒退")
        c.execute("UPDATE tasks SET phase=?,percent=?,error=?,updated=? WHERE id=?", (body.phase, body.percent, body.error, time.time(), task_id))
        c.execute("UPDATE devices SET last_seen=? WHERE device_id=?", (now(),device_id))
        c.execute("INSERT INTO task_events(task_id,phase,percent,error,created) VALUES(?,?,?,?,?)", (task_id, body.phase, body.percent, body.error, time.time()))
    return {"success": True}


@app.get("/api/v1/devices/{device_id}/ota/tasks/{task_id}")
def own_task(device_id: str, task_id: str, device=Depends(device_auth)):
    with db() as c:
        expire(c)
        row = c.execute("SELECT * FROM tasks WHERE id=? AND device_id=?", (task_id,device_id)).fetchone()
        if not row:
            raise HTTPException(404,"任务不存在")
        return task_view(row)


@app.get("/api/v1/ota/firmwares/{release_id}/download")
def download(release_id: str, device=Depends(device_auth)):
    with db() as c:
        release = c.execute("SELECT * FROM releases WHERE id=?", (release_id,)).fetchone()
        task = c.execute("SELECT 1 FROM tasks WHERE device_id=? AND release_id=? AND phase IN ('downloading','validating')", (device["device_id"], release_id)).fetchone()
    if not release or not task or json.loads(release["metadata"])["board"] != device["board"]:
        raise HTTPException(403, "无匹配的下载任务")
    return FileResponse(ROOT / "ota/releases" / release_id / "firmware.bin", media_type="application/octet-stream")


# Inject existing authentication/storage functions without creating a second application.
import sys
control.install(app, sys.modules[__name__])
xiaozhi_mcp.install(app, sys.modules[__name__])

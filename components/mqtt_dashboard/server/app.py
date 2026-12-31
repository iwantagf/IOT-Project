#!/usr/bin/env python3
"""
Smart Parking RBAC Backend & Static Web Server (Zero external pip dependencies).
- Serves web assets from components/mqtt_dashboard/web/
- Enforces server-side session auth (HttpOnly cookie + Bearer token) and strict RBAC
- Never exposes MQTT credentials before authentication or across roles
- Bridges internal state via Mosquitto CLI using server-side credentials only
"""

import argparse
import hashlib
import hmac
import json
import mimetypes
import os
import re
import secrets
import subprocess
import threading
import time
from http import cookies
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse

SERVER_DIR = Path(__file__).resolve().parent
DASHBOARD_DIR = SERVER_DIR.parent
WEB_DIR = DASHBOARD_DIR / "web"
SECRETS_PATH = SERVER_DIR / "mqtt_secrets.json"
SESSION_COOKIE = "sp_sid"
SESSION_TTL_S = 12 * 3600


def sha256_hex(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def normalize_uid(raw: str):
    clean = re.sub(r"[^0-9A-Fa-f]", "", str(raw or "")).upper()
    if len(clean) != 8:
        return None
    return ":".join(clean[i : i + 2] for i in range(0, 8, 2))


def calc_fee_vnd(duration_s: int) -> int:
    if duration_s <= 900:
        return 0
    blocks = (duration_s - 900 + 1799) // 1800
    return blocks * 5000


class ParkingBackendState:
    def __init__(self, cfg: dict):
        self.cfg = cfg
        self.mqtt_host = cfg.get("mqtt_host", "127.0.0.1")
        self.mqtt_port = int(cfg.get("mqtt_port", 1883))
        self.mqtt_ws_port = int(cfg.get("mqtt_ws_port", 9001))
        self.topic_prefix = str(cfg.get("topic_prefix", "smart_parking/gate1")).rstrip("/")

        self.lock = threading.RLock()
        self.sessions = {}  # sid -> dict
        self.broker_online = False
        self.esp_online = False
        self.status = {}
        self.env = {}
        self.guard_status = {}
        self.cards = []
        self.parked = []
        self.user_vehicles = {}  # uid_colon -> {parked, entry_uptime_s, uptime_s, synced_at}
        self.logs = []
        self.uptime_base_s = 0
        self.uptime_synced_at = 0.0
        self.auth_waiters = {}  # req_id -> {event, result}
        self._stop = threading.Event()
        self._sub_proc = None

        # Current server-side admin SHA-256 credentials (kept synced if changed)
        adm = cfg["web_accounts"]["admin"]
        self.admin_user_hash = sha256_hex(adm["username"])
        self.admin_pass_hash = adm["password_sha256"]

    def start_mqtt_listener(self):
        t = threading.Thread(target=self._mqtt_loop, daemon=True)
        t.start()

    def stop(self):
        self._stop.set()
        if self._sub_proc is not None:
            try:
                self._sub_proc.terminate()
            except Exception:
                pass

    def _mqtt_admin_creds(self):
        acct = self.cfg["mqtt_accounts"]["admin"]
        return acct["username"], acct["password"]

    def mqtt_publish(self, subtopic: str, payload: dict, retain: bool = False) -> bool:
        user, pwd = self._mqtt_admin_creds()
        topic = f"{self.topic_prefix}/{subtopic.lstrip('/')}"
        cmd = [
            "mosquitto_pub",
            "-h", self.mqtt_host,
            "-p", str(self.mqtt_port),
            "-u", user,
            "-P", pwd,
            "-t", topic,
            "-m", json.dumps(payload, separators=(",", ":")),
        ]
        if retain:
            cmd.append("-r")
        try:
            res = subprocess.run(cmd, capture_output=True, timeout=4, check=False)
            return res.returncode == 0
        except Exception:
            return False

    def _mqtt_loop(self):
        user, pwd = self._mqtt_admin_creds()
        topic = f"{self.topic_prefix}/#"
        while not self._stop.is_set():
            cmd = [
                "mosquitto_sub",
                "-h", self.mqtt_host,
                "-p", str(self.mqtt_port),
                "-u", user,
                "-P", pwd,
                "-t", topic,
                "-F", "%t\t%p",
            ]
            try:
                proc = subprocess.Popen(
                    cmd,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                    bufsize=1,
                )
                self._sub_proc = proc
                with self.lock:
                    self.broker_online = True
                assert proc.stdout is not None
                for line in proc.stdout:
                    if self._stop.is_set():
                        break
                    line = line.rstrip("\r\n")
                    if "\t" not in line:
                        continue
                    t_name, raw_payload = line.split("\t", 1)
                    self._handle_mqtt_msg(t_name, raw_payload)
                proc.wait(timeout=2)
            except Exception:
                pass
            with self.lock:
                self.broker_online = False
            self._stop.wait(2.0)

    def _handle_mqtt_msg(self, topic: str, raw: str):
        prefix = self.topic_prefix + "/"
        if not topic.startswith(prefix):
            return
        sub = topic[len(prefix):]

        if sub == "online":
            with self.lock:
                self.esp_online = raw.strip().lower() == "online"
            return

        try:
            data = json.loads(raw)
        except Exception:
            return

        now = time.time()
        with self.lock:
            self.broker_online = True
            if sub == "status" and isinstance(data, dict):
                self.status = data
                if "uptime_s" in data:
                    self.uptime_base_s = int(data["uptime_s"])
                    self.uptime_synced_at = now
                if "dht_valid" in data:
                    self.env = {
                        "dht_valid": bool(data.get("dht_valid")),
                        "temp_c": float(data.get("temp_c", 0.0)),
                        "hum_pct": float(data.get("hum_pct", 0.0)),
                        "fire_alert": bool(data.get("fire_alert", False)),
                        "uptime_s": int(data.get("uptime_s", self.uptime_base_s)),
                    }
            elif sub == "env" and isinstance(data, dict):
                self.env = data
                if "uptime_s" in data:
                    self.uptime_base_s = int(data["uptime_s"])
                    self.uptime_synced_at = now
            elif sub == "guard/status" and isinstance(data, dict):
                self.guard_status = data
                if "uptime_s" in data:
                    self.uptime_base_s = int(data["uptime_s"])
                    self.uptime_synced_at = now
            elif sub == "cards" and isinstance(data, dict):
                if isinstance(data.get("cards"), list):
                    self.cards = data["cards"]
            elif sub == "parked" and isinstance(data, dict):
                if isinstance(data.get("parked"), list):
                    self.parked = data["parked"]
            elif sub == "guard/parked" and isinstance(data, dict):
                if isinstance(data.get("parked"), list) and not self.parked:
                    self.parked = data["parked"]
            elif sub.startswith("user/") and isinstance(data, dict):
                u = normalize_uid(data.get("uid") or sub[5:])
                if u:
                    self.user_vehicles[u] = {
                        "parked": bool(data.get("parked", False)),
                        "entry_uptime_s": int(data.get("entry_uptime_s", 0)),
                        "uptime_s": int(data.get("uptime_s", self.uptime_base_s)),
                        "synced_at": now,
                    }
            elif sub == "event" and isinstance(data, dict):
                entry = dict(data)
                entry.setdefault("ts", int(now))
                self.logs.insert(0, entry)
                if len(self.logs) > 200:
                    self.logs.pop()
            elif sub == "auth_res" and isinstance(data, dict):
                req_id = str(data.get("req_id", ""))
                waiter = self.auth_waiters.get(req_id)
                if waiter is not None:
                    waiter["result"] = data
                    waiter["event"].set()

    def current_uptime_s(self) -> int:
        with self.lock:
            if self.uptime_synced_at <= 0:
                return 0
            return self.uptime_base_s + max(0, int(time.time() - self.uptime_synced_at))

    def verify_admin_credentials(self, username: str, password: str):
        u_hash = sha256_hex(username)
        p_hash = sha256_hex(password)

        # If ESP32 is online, verify directly with ESP32 NVS auth first
        with self.lock:
            esp_up = self.esp_online and self.broker_online
        if esp_up:
            req_id = "srv_" + secrets.token_hex(6)
            ev = threading.Event()
            with self.lock:
                self.auth_waiters[req_id] = {"event": ev, "result": None}
            ok_pub = self.mqtt_publish(
                "cmd/auth",
                {
                    "action": "verify",
                    "auth_user": u_hash,
                    "auth_pass": p_hash,
                    "req_id": req_id,
                },
            )
            if ok_pub and ev.wait(timeout=1.5):
                with self.lock:
                    waiter = self.auth_waiters.pop(req_id, None)
                res = waiter["result"] if waiter else None
                if res is not None:
                    if res.get("ok"):
                        with self.lock:
                            self.admin_user_hash = u_hash
                            self.admin_pass_hash = p_hash
                        return True, u_hash, p_hash
                    return False, "", ""
            else:
                with self.lock:
                    self.auth_waiters.pop(req_id, None)

        # Fallback when ESP32 is offline: verify against server-side secrets
        ok = hmac.compare_digest(u_hash, self.admin_user_hash) and hmac.compare_digest(
            p_hash, self.admin_pass_hash
        )
        return ok, (u_hash if ok else ""), (p_hash if ok else "")

    def verify_guard_credentials(self, username: str, password: str) -> bool:
        grd = self.cfg["web_accounts"]["guard"]
        return hmac.compare_digest(username, grd["username"]) and hmac.compare_digest(
            sha256_hex(password), grd["password_sha256"]
        )

    def verify_user_credentials(self, ident: str):
        ident = str(ident or "").strip()
        if not ident:
            return False, None, None, "Vui lòng nhập mã UID thẻ (VD: AA:BB:CC:DD) hoặc biển số."

        uid = normalize_uid(ident)
        with self.lock:
            cards_copy = list(self.cards)

        matched = None
        if uid:
            for c in cards_copy:
                if normalize_uid(c.get("uid")) == uid:
                    matched = c
                    break
        if matched is None:
            q = ident.lower()
            for c in cards_copy:
                if str(c.get("label", "")).strip().lower() == q:
                    matched = c
                    uid = normalize_uid(c.get("uid"))
                    break

        if not uid:
            return False, None, None, "UID thẻ không hợp lệ (nhập 8 ký tự hex, VD: AA:BB:CC:DD) hoặc không tìm thấy biển số."

        label = str(matched.get("label") or uid) if matched is not None else "Khách vãng lai"
        return True, uid, label, ""

    def create_session(self, role: str, label: str, uid: str = "", u_hash: str = "", p_hash: str = "") -> str:
        sid = secrets.token_urlsafe(32)
        with self.lock:
            self.sessions[sid] = {
                "role": role,
                "label": label,
                "uid": uid,
                "admin_user_hash": u_hash if role == "admin" else "",
                "admin_pass_hash": p_hash if role == "admin" else "",
                "exp": time.time() + SESSION_TTL_S,
            }
        return sid

    def get_session(self, sid: str):
        if not sid:
            return None
        with self.lock:
            sess = self.sessions.get(sid)
            if not sess:
                return None
            if time.time() > sess["exp"]:
                self.sessions.pop(sid, None)
                return None
            return dict(sess)

    def delete_session(self, sid: str):
        if not sid:
            return
        with self.lock:
            self.sessions.pop(sid, None)

    def get_user_4_metrics(self, uid: str) -> dict:
        uid = normalize_uid(uid) or ""
        now_up = self.current_uptime_s()
        with self.lock:
            env = dict(self.env) if self.env else {}
            if not env and self.status:
                env = {
                    "dht_valid": bool(self.status.get("dht_valid", False)),
                    "temp_c": float(self.status.get("temp_c", 0.0)),
                    "hum_pct": float(self.status.get("hum_pct", 0.0)),
                }

            parked_entry = None
            for p in self.parked:
                if normalize_uid(p.get("uid")) == uid:
                    parked_entry = p
                    break
            uv = self.user_vehicles.get(uid)

        is_parked = False
        duration_s = 0
        if parked_entry is not None:
            is_parked = True
            entry_up = int(parked_entry.get("entry_uptime_s", 0))
            duration_s = max(0, now_up - entry_up) if now_up >= entry_up else 0
        elif uv is not None and uv.get("parked"):
            is_parked = True
            ref_up = int(uv.get("uptime_s", 0)) + max(0, int(time.time() - uv.get("synced_at", time.time())))
            duration_s = max(0, ref_up - int(uv.get("entry_uptime_s", 0)))

        return {
            "dht_valid": bool(env.get("dht_valid", False)),
            "temp_c": round(float(env.get("temp_c", 0.0)), 1),
            "hum_pct": round(float(env.get("hum_pct", 0.0)), 1),
            "parked": is_parked,
            "parked_seconds": duration_s if is_parked else 0,
            "fee_vnd": calc_fee_vnd(duration_s) if is_parked else 0,
        }

    def get_guard_state(self) -> dict:
        with self.lock:
            src = self.guard_status or self.status
            labels = {}
            for c in self.cards:
                u = normalize_uid(c.get("uid"))
                if u and c.get("label"):
                    labels[u] = c["label"]
            parked_list = []
            for p in self.parked:
                u = normalize_uid(p.get("uid")) or str(p.get("uid", ""))
                parked_list.append(
                    {
                        "uid": u,
                        "label": p.get("label") or labels.get(u, "Khách vãng lai"),
                        "entry_uptime_s": int(p.get("entry_uptime_s", 0)),
                    }
                )
            total = int(src.get("total_slots", 6))
            occ = int(src.get("occupied_slots", 0))
            free = int(src.get("free_slots", max(0, total - occ)))
            return {
                "broker_online": self.broker_online,
                "esp_online": self.esp_online,
                "total_slots": total,
                "occupied_slots": occ,
                "free_slots": free,
                "barrier_open": bool(src.get("barrier_open", False)),
                "ir_before": bool(src.get("ir_before", False)),
                "ir_after": bool(src.get("ir_after", False)),
                "dht_valid": bool(src.get("dht_valid", self.env.get("dht_valid", False))),
                "temp_c": round(float(src.get("temp_c", self.env.get("temp_c", 0.0))), 1),
                "hum_pct": round(float(src.get("hum_pct", self.env.get("hum_pct", 0.0))), 1),
                "fire_alert": bool(src.get("fire_alert", self.env.get("fire_alert", False))),
                "uptime_s": self.current_uptime_s(),
                "parked": parked_list,
            }

    def get_portal_summary(self) -> dict:
        with self.lock:
            src = self.guard_status or self.status
            total = int(src.get("total_slots", 0))
            occ = int(src.get("occupied_slots", 0))
            free = int(src.get("free_slots", max(0, total - occ)))
            return {
                "broker_online": self.broker_online,
                "free_slots": free,
                "total_slots": total,
                "barrier_open": bool(src.get("barrier_open", False)),
                "dht_valid": bool(self.env.get("dht_valid", src.get("dht_valid", False))),
                "temp_c": round(float(self.env.get("temp_c", src.get("temp_c", 0.0))), 1),
                "hum_pct": round(float(self.env.get("hum_pct", src.get("hum_pct", 0.0))), 1),
                "fire_alert": bool(self.env.get("fire_alert", src.get("fire_alert", False))),
            }


def make_handler(state: ParkingBackendState):
    class SmartParkingHandler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            pass

        def _send_json(self, code: int, data: dict, extra_headers=None):
            body = json.dumps(data, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            if extra_headers:
                for k, v in extra_headers:
                    self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)

        def _read_json_body(self):
            try:
                length = int(self.headers.get("Content-Length", "0"))
            except ValueError:
                return None
            if length <= 0 or length > 32768:
                return {}
            raw = self.rfile.read(length)
            try:
                return json.loads(raw.decode("utf-8"))
            except Exception:
                return None

        def _extract_sid(self) -> str:
            auth_hdr = self.headers.get("Authorization", "")
            if auth_hdr.startswith("Bearer "):
                return auth_hdr[7:].strip()
            raw_cookie = self.headers.get("Cookie", "")
            if raw_cookie:
                c = cookies.SimpleCookie()
                try:
                    c.load(raw_cookie)
                    if SESSION_COOKIE in c:
                        return c[SESSION_COOKIE].value
                except Exception:
                    pass
            return ""

        def _require_role(self, allowed_roles):
            sid = self._extract_sid()
            sess = state.get_session(sid)
            if sess is None:
                self._send_json(401, {"error": "UNAUTHORIZED", "message": "Chưa đăng nhập"})
                return None
            if sess["role"] not in allowed_roles:
                self._send_json(403, {"error": "FORBIDDEN", "message": "Không đủ quyền truy cập"})
                return None
            return sess

        def do_GET(self):
            parsed = urlparse(self.path)
            path = parsed.path

            if path == "/api/portal/summary":
                self._send_json(200, state.get_portal_summary())
                return

            if path == "/api/auth/session":
                sid = self._extract_sid()
                sess = state.get_session(sid)
                if sess is None:
                    self._send_json(401, {"authenticated": False})
                    return
                self._send_json(
                    200,
                    {
                        "authenticated": True,
                        "role": sess["role"],
                        "label": sess["label"],
                        "uid": sess["uid"],
                    },
                )
                return

            if path == "/api/mqtt/config":
                sess = self._require_role({"admin", "guard", "user"})
                if sess is None:
                    return
                role = sess["role"]
                acct = state.cfg["mqtt_accounts"][role]
                prefix = state.topic_prefix
                resp = {
                    "role": role,
                    "ws_port": state.mqtt_ws_port,
                    "topic_prefix": prefix,
                    "username": acct["username"],
                    "password": acct["password"],
                }
                if role == "admin":
                    resp["subscribe_topics"] = [
                        f"{prefix}/online",
                        f"{prefix}/status",
                        f"{prefix}/event",
                        f"{prefix}/cards",
                        f"{prefix}/parked",
                        f"{prefix}/auth_res",
                    ]
                    resp["admin_user_hash"] = sess["admin_user_hash"]
                    resp["admin_pass_hash"] = sess["admin_pass_hash"]
                elif role == "guard":
                    resp["subscribe_topics"] = [
                        f"{prefix}/online",
                        f"{prefix}/env",
                        f"{prefix}/guard/status",
                        f"{prefix}/guard/parked",
                    ]
                else:
                    uid_hex = re.sub(r"[^0-9A-F]", "", sess["uid"])
                    resp["uid"] = sess["uid"]
                    resp["subscribe_topics"] = [
                        f"{prefix}/env",
                        f"{prefix}/user/{uid_hex}",
                    ]
                self._send_json(200, resp)
                return

            if path == "/api/admin/state":
                if self._require_role({"admin"}) is None:
                    return
                with state.lock:
                    self._send_json(
                        200,
                        {
                            "broker_online": state.broker_online,
                            "esp_online": state.esp_online,
                            "status": state.status,
                            "cards": state.cards,
                            "logs": state.logs[:50],
                        },
                    )
                return

            if path == "/api/admin/logs":
                if self._require_role({"admin"}) is None:
                    return
                with state.lock:
                    self._send_json(200, {"logs": state.logs})
                return

            if path == "/api/admin/cards":
                if self._require_role({"admin"}) is None:
                    return
                with state.lock:
                    self._send_json(200, {"cards": state.cards})
                return

            if path == "/api/guard/state":
                if self._require_role({"guard", "admin"}) is None:
                    return
                self._send_json(200, state.get_guard_state())
                return

            if path == "/api/user/me":
                sess = self._require_role({"user"})
                if sess is None:
                    return
                self._send_json(200, state.get_user_4_metrics(sess["uid"]))
                return

            if path.startswith("/api/"):
                self._send_json(404, {"error": "NOT_FOUND"})
                return

            self._serve_static(path)

        def do_POST(self):
            parsed = urlparse(self.path)
            path = parsed.path

            if path == "/api/auth/logout":
                sid = self._extract_sid()
                state.delete_session(sid)
                self._send_json(
                    200,
                    {"ok": True},
                    extra_headers=[
                        ("Set-Cookie", f"{SESSION_COOKIE}=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict")
                    ],
                )
                return

            body = self._read_json_body()
            if body is None:
                self._send_json(400, {"error": "INVALID_JSON"})
                return

            if path == "/api/auth/login":
                role = str(body.get("role", "")).strip().lower()
                if role == "admin":
                    u = str(body.get("username", "")).strip()
                    p = str(body.get("password", ""))
                    ok, uh, ph = state.verify_admin_credentials(u, p)
                    if not ok:
                        self._send_json(401, {"error": "INVALID_CREDENTIALS", "message": "Sai tài khoản hoặc mật khẩu Admin."})
                        return
                    sid = state.create_session("admin", u, u_hash=uh, p_hash=ph)
                    self._send_json(
                        200,
                        {"ok": True, "role": "admin", "label": u, "token": sid},
                        extra_headers=[
                            ("Set-Cookie", f"{SESSION_COOKIE}={sid}; Path=/; Max-Age={SESSION_TTL_S}; HttpOnly; SameSite=Strict")
                        ],
                    )
                    return

                if role == "guard":
                    u = str(body.get("username", "")).strip()
                    p = str(body.get("password", ""))
                    if not state.verify_guard_credentials(u, p):
                        self._send_json(401, {"error": "INVALID_CREDENTIALS", "message": "Sai tài khoản hoặc mật khẩu Bảo vệ."})
                        return
                    sid = state.create_session("guard", "Bảo vệ")
                    self._send_json(
                        200,
                        {"ok": True, "role": "guard", "label": "Bảo vệ", "token": sid},
                        extra_headers=[
                            ("Set-Cookie", f"{SESSION_COOKIE}={sid}; Path=/; Max-Age={SESSION_TTL_S}; HttpOnly; SameSite=Strict")
                        ],
                    )
                    return

                if role == "user":
                    ident = str(body.get("ident", "")).strip()
                    ok, uid, label, err_msg = state.verify_user_credentials(ident)
                    if not ok:
                        self._send_json(401, {"error": "INVALID_UID", "message": err_msg})
                        return
                    sid = state.create_session("user", label, uid=uid)
                    self._send_json(
                        200,
                        {"ok": True, "role": "user", "uid": uid, "label": label, "token": sid},
                        extra_headers=[
                            ("Set-Cookie", f"{SESSION_COOKIE}={sid}; Path=/; Max-Age={SESSION_TTL_S}; HttpOnly; SameSite=Strict")
                        ],
                    )
                    return

                self._send_json(400, {"error": "INVALID_ROLE"})
                return

            if path == "/api/guard/barrier":
                if self._require_role({"guard", "admin"}) is None:
                    return
                cmd = str(body.get("cmd", "")).upper()
                if cmd not in ("OPEN", "CLOSE"):
                    self._send_json(400, {"error": "INVALID_CMD"})
                    return
                with state.lock:
                    payload = {
                        "cmd": cmd,
                        "auth_user": state.admin_user_hash,
                        "auth_pass": state.admin_pass_hash,
                    }
                ok = state.mqtt_publish("cmd/barrier", payload)
                self._send_json(200 if ok else 502, {"ok": ok})
                return

            if path == "/api/guard/slots":
                if self._require_role({"guard", "admin"}) is None:
                    return
                with state.lock:
                    payload = {
                        "auth_user": state.admin_user_hash,
                        "auth_pass": state.admin_pass_hash,
                    }
                if "delta" in body and int(body["delta"]) in (-1, 1):
                    payload["delta"] = int(body["delta"])
                elif "occupied_slots" in body and int(body["occupied_slots"]) == 0:
                    payload["occupied_slots"] = 0
                else:
                    self._send_json(400, {"error": "INVALID_SLOT_CMD"})
                    return
                ok = state.mqtt_publish("cmd/slots", payload)
                self._send_json(200 if ok else 502, {"ok": ok})
                return

            self._send_json(404, {"error": "NOT_FOUND"})

        def _serve_static(self, req_path: str):
            rel = "index.html" if req_path in ("", "/") else req_path.lstrip("/")
            try:
                target = (WEB_DIR / rel).resolve()
                target.relative_to(WEB_DIR.resolve())
            except Exception:
                self._send_json(403, {"error": "FORBIDDEN"})
                return
            if not target.is_file():
                self._send_json(404, {"error": "NOT_FOUND"})
                return
            ctype, _ = mimetypes.guess_type(str(target))
            data = target.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", f"{ctype or 'application/octet-stream'}; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

    return SmartParkingHandler


def main():
    parser = argparse.ArgumentParser(description="Smart Parking RBAC Web & Auth Server")
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--mqtt-host", default=None)
    parser.add_argument("--mqtt-port", type=int, default=None)
    parser.add_argument("--mqtt-ws-port", type=int, default=None)
    parser.add_argument("--secrets", default=str(SECRETS_PATH))
    args = parser.parse_args()

    with open(args.secrets, "r", encoding="utf-8") as f:
        cfg = json.load(f)
    if args.mqtt_host:
        cfg["mqtt_host"] = args.mqtt_host
    if args.mqtt_port:
        cfg["mqtt_port"] = args.mqtt_port
    if args.mqtt_ws_port:
        cfg["mqtt_ws_port"] = args.mqtt_ws_port

    state = ParkingBackendState(cfg)
    state.start_mqtt_listener()

    httpd = ThreadingHTTPServer((args.host, args.port), make_handler(state))
    print(f"[SmartParking RBAC Server] http://{args.host}:{args.port}  (MQTT {state.mqtt_host}:{state.mqtt_port})")
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        state.stop()
        httpd.server_close()


if __name__ == "__main__":
    main()

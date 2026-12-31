#!/usr/bin/env python3
"""i2r ③ 내 아마존 서버 백엔드: MQTT <-> MongoDB <-> 앱(HTTP API)

하는 일
  - 서버 계정으로 Mosquitto(127.0.0.1:1883)에 접속해 i2r/{그룹}/out 을 듣는다.
  - 메시지를 보낸 보드를 MongoDB devices 에 자동 등록한다 (사용자가 따로 추가하지 않음).
  - 상태 메시지(온도, 습도, 입력, 출력)를 MongoDB records(시계열)에 저장한다 (AI 학습용 기록).
  - 앱의 명령(so, bio, sch, bs, gs, st)을 i2r/{그룹}/in 으로 보낸다. si(Wi-Fi 설정)는 보내지 않는다.
  - 앱에 실시간 메시지를 SSE(/api/events)로 보낸다.

보드 메시지는 i2r.link v2.0 모양이다 (③ aws 펌웨어 = i2r.link 펌웨어에서 인증서만 뺀 것).
규칙, 스케줄, 센서 트리거, 보정은 보드에 저장된다. 서버는 이름, 기록만 저장한다.

접속키: /api/login?k=<ACCESS_KEY> 가 쿠키를 주고, 다른 /api 는 모두 이 쿠키를 확인한다.
연결 코드: /api/connect-code 는 보드에 넣을 서버 계정을 한 줄로 준다 (i2r-aws1.<base64url JSON s,p,u,w,g>).
  펌웨어 페이지(③ 칸)가 이 코드를 풀어 USB나 블루투스로 보드에만 보낸다. 비밀번호가 들어 있어 쿠키가 있을 때만 준다.
비밀 값(MQTT 비밀번호, 접속키)은 로그에 찍지 않는다.

필요한 것: python3-paho-mqtt, python3-pymongo (우분투 24.04 기본 패키지). 설정은 /etc/i2r/server.env
"""
import base64
import hmac
import json
import os
import queue
import re
import sys
import threading
import time
from datetime import datetime, timedelta, timezone
from http.cookies import SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

import paho.mqtt.client as mqtt
from pymongo import MongoClient

ENV_FILE = os.environ.get("I2R_ENV", "/etc/i2r/server.env")
HTTP_PORT = int(os.environ.get("I2R_HTTP_PORT", "8081"))
ONLINE_SEC = 75          # 보드는 30초마다 하트비트. 이보다 오래 소식이 없으면 offline
RETENTION_DAYS = 365     # 기록 보관 기간 (지나면 MongoDB 가 저절로 지움)
ALLOWED = {"so", "bio", "sch", "bs", "gs", "st", "setTime"}  # 앱이 보낼 수 있는 명령
MAC_RE = re.compile(r"^[0-9A-F]{2}(:[0-9A-F]{2}){5}$")
KST = timezone(timedelta(hours=9))


def log(*a):
    print(time.strftime("%F %T"), *a, flush=True)


def load_env(path):
    env = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if "=" in line and not line.startswith("#"):
                k, v = line.split("=", 1)
                env[k.strip()] = v.strip().strip('"')
    for k in ("MQTT_USER", "MQTT_PASS", "GROUP", "ACCESS_KEY"):
        if not env.get(k):
            sys.exit(f"{path} 에 {k} 가 없습니다")
    return env


ENV = load_env(ENV_FILE)
GROUP = ENV["GROUP"]
TOPIC_OUT = f"i2r/{GROUP}/out"
TOPIC_IN = f"i2r/{GROUP}/in"

# ------------------------------------------------------------------ MongoDB
mongo = MongoClient("mongodb://127.0.0.1:27017", serverSelectionTimeoutMS=5000)
db = mongo["i2r"]
if "records" not in db.list_collection_names():
    db.create_collection(
        "records",
        timeseries={"timeField": "ts", "metaField": "mac", "granularity": "seconds"},
        expireAfterSeconds=RETENTION_DAYS * 86400,
    )
    log("records 시계열 컬렉션을 만들었습니다")
devices = db["devices"]
records = db["records"]

# ------------------------------------------------------------------ 실시간 (SSE)
clients = set()
clients_lock = threading.Lock()


def broadcast(obj):
    line = json.dumps(obj, ensure_ascii=False)
    with clients_lock:
        for q in list(clients):
            try:
                q.put_nowait(line)
            except queue.Full:
                pass


def device_view(d, now=None):
    now = now or datetime.now(timezone.utc)
    last = d.get("lastSeen")
    if last is not None and last.tzinfo is None:
        last = last.replace(tzinfo=timezone.utc)
    return {
        "mac": d["_id"],
        "type": d.get("type", ""),
        "ver": d.get("ver", ""),
        "names": d.get("names", {}),
        "state": d.get("state", {}),
        "lastSeen": int(last.timestamp() * 1000) if last else 0,
        "online": bool(last and (now - last).total_seconds() < ONLINE_SEC),
    }


def all_devices():
    now = datetime.now(timezone.utc)
    return [device_view(d, now) for d in devices.find().sort("_id", 1)]


# ------------------------------------------------------------------ MQTT
def on_connect(c, userdata, flags, rc, props=None):
    log("MQTT 접속", rc)
    c.subscribe(TOPIC_OUT)
    # 접속하자마자 그룹의 모든 보드에 gs 를 물어 목록을 채운다 (m 이 없으면 모든 보드가 답함)
    c.publish(TOPIC_IN, json.dumps({"c": "gs"}))


def on_message(c, userdata, msg):
    try:
        d = json.loads(msg.payload.decode("utf-8"))
    except Exception:
        return
    if not isinstance(d, dict):
        return
    mac = str(d.get("fr") or d.get("m") or "").upper()
    if not MAC_RE.match(mac):
        return
    now = datetime.now(timezone.utc)
    upd = {"lastSeen": now}
    if d.get("t"):
        upd["type"] = str(d["t"])[:20]
    if d.get("c") == "gs" and d.get("ver"):
        upd["ver"] = str(d["ver"])[:20]
    is_status = "out" in d and "in" in d and "c" not in d
    if is_status:
        st = {k: d[k] for k in ("in", "out") if isinstance(d.get(k), list)}
        for k in ("temp", "humi", "voltAdc", "voltBat"):
            if isinstance(d.get(k), (int, float)):
                st[k] = d[k]
        upd["state"] = st
    res = devices.update_one({"_id": mac}, {"$set": upd, "$setOnInsert": {"created": now}}, upsert=True)
    if res.upserted_id:
        log("새 보드 자동 등록", mac, d.get("t", ""))
        c.publish(TOPIC_IN, json.dumps({"c": "gs", "m": mac}))  # 버전을 알아 둔다
    if is_status:
        # ts 는 MongoDB 날짜라 늘 UTC (조회, 자동 삭제용). kst 는 사람이 보는 한국 시간
        rec = {"ts": now, "kst": now.astimezone(KST).strftime("%Y-%m-%d %H:%M:%S"),
               "mac": mac, "in": d.get("in"), "out": d.get("out")}
        for k in ("temp", "humi", "voltAdc", "voltBat"):
            if isinstance(d.get(k), (int, float)):
                rec[k] = d[k]
        records.insert_one(rec)
    broadcast({"type": "msg", "mac": mac, "data": d, "new": bool(res.upserted_id)})


mq = None
try:
    mq = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="i2r-backend")  # paho 2.x
except AttributeError:
    mq = mqtt.Client(client_id="i2r-backend")  # paho 1.x (우분투 24.04 기본)
mq.username_pw_set(ENV["MQTT_USER"], ENV["MQTT_PASS"])
mq.on_connect = on_connect
mq.on_message = on_message
mq.reconnect_delay_set(1, 30)


def send_cmd(mac, cmd):
    cmd = dict(cmd)
    if mac:
        cmd["m"] = mac
    mq.publish(TOPIC_IN, json.dumps(cmd, ensure_ascii=False))


# offline 으로 바뀐 보드를 앱에 알린다
def watch_online():
    prev = {}
    while True:
        time.sleep(10)
        try:
            cur = {d["mac"]: d["online"] for d in all_devices()}
            if cur != prev:
                broadcast({"type": "devices", "devices": all_devices()})
                prev = cur
        except Exception as e:
            log("watch_online", e)


# ------------------------------------------------------------------ HTTP API
def clean_name(v):
    return str(v or "").strip()[:24]


class Api(BaseHTTPRequestHandler):
    server_version = "i2r"

    def log_message(self, fmt, *args):  # 접속키가 든 주소를 로그에 남기지 않는다
        pass

    def send(self, code, body=b"", ctype="application/json; charset=utf-8", headers=None):
        if isinstance(body, (dict, list)):
            body = json.dumps(body, ensure_ascii=False).encode("utf-8")
        elif isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def authed(self):
        c = SimpleCookie(self.headers.get("Cookie", ""))
        k = c["i2rk"].value if "i2rk" in c else ""
        return hmac.compare_digest(k.encode(), ENV["ACCESS_KEY"].encode())

    def body_json(self):
        n = int(self.headers.get("Content-Length") or 0)
        if n <= 0 or n > 8192:
            return None
        try:
            return json.loads(self.rfile.read(n).decode("utf-8"))
        except Exception:
            return None

    def do_GET(self):
        u = urlparse(self.path)
        q = parse_qs(u.query)
        if u.path == "/api/login":
            k = (q.get("k") or [""])[0]
            if hmac.compare_digest(k.encode(), ENV["ACCESS_KEY"].encode()):
                cookie = f"i2rk={k}; Path=/; Max-Age=315360000; Secure; HttpOnly; SameSite=Lax"
                return self.send(302, b"", headers={"Location": "/", "Set-Cookie": cookie})
            return self.send(302, b"", headers={"Location": "/?bad=1"})
        if not self.authed():
            return self.send(401, {"error": "key"})
        if u.path == "/api/me":
            return self.send(200, {"ok": True, "server": ENV.get("SERVER", ""), "mqtt": mq.is_connected()})
        if u.path == "/api/devices":
            return self.send(200, all_devices())
        if u.path == "/api/connect-code":
            info = {"s": ENV.get("SERVER", ""), "p": int(ENV.get("MQTT_PORT", "1883")),
                    "u": ENV["MQTT_USER"], "w": ENV["MQTT_PASS"], "g": GROUP}
            raw = json.dumps(info, separators=(",", ":")).encode()
            code = "i2r-aws1." + base64.urlsafe_b64encode(raw).decode().rstrip("=")
            return self.send(200, {"code": code}, headers={"Cache-Control": "no-store"})
        if u.path == "/api/events":
            return self.events()
        if u.path in ("/api/records", "/api/records.csv"):
            mac = (q.get("mac") or [""])[0].upper()
            if not MAC_RE.match(mac):
                return self.send(400, {"error": "mac"})
            try:
                hours = max(1, min(24 * 366, int((q.get("hours") or ["24"])[0])))
            except ValueError:
                hours = 24
            since = datetime.now(timezone.utc) - timedelta(hours=hours)
            cur = records.find({"mac": mac, "ts": {"$gte": since}}, {"_id": 0, "mac": 0}).sort("ts", 1).limit(50000)
            rows = list(cur)
            if u.path == "/api/records":
                out = []
                for r in rows:
                    ts = r["ts"].replace(tzinfo=timezone.utc) if r["ts"].tzinfo is None else r["ts"]
                    out.append([int(ts.timestamp() * 1000), r.get("temp"), r.get("humi"), r.get("in"), r.get("out")])
                return self.send(200, out)
            # 입출력 칸 수는 기록에 맞춘다 (i2r-02/03 은 4개, i2r-04 는 8개)
            n_in = max([len(r["in"]) for r in rows if isinstance(r.get("in"), list)] or [4])
            n_out = max([len(r["out"]) for r in rows if isinstance(r.get("out"), list)] or [4])
            head = ["time", "temp", "humi"] + [f"in{i + 1}" for i in range(n_in)] + [f"out{i + 1}" for i in range(n_out)]
            lines = [",".join(head)]
            for r in rows:
                ts = r["ts"].replace(tzinfo=timezone.utc) if r["ts"].tzinfo is None else r["ts"]
                ins = (r.get("in") if isinstance(r.get("in"), list) else []) + [""] * n_in
                outs = (r.get("out") if isinstance(r.get("out"), list) else []) + [""] * n_out
                vals = [ts.astimezone(KST).strftime("%Y-%m-%d %H:%M:%S"),
                        "" if r.get("temp") is None else r["temp"],
                        "" if r.get("humi") is None else r["humi"]] + ins[:n_in] + outs[:n_out]
                lines.append(",".join(str(v) for v in vals))
            name = f"i2r-{mac.replace(':', '')[-4:]}-{hours}h.csv"
            return self.send(200, "\r\n".join(lines) + "\r\n", "text/csv; charset=utf-8",
                             {"Content-Disposition": f'attachment; filename="{name}"'})
        return self.send(404, {"error": "not found"})

    def do_POST(self):
        u = urlparse(self.path)
        if not self.authed():
            return self.send(401, {"error": "key"})
        b = self.body_json()
        if not isinstance(b, dict):
            return self.send(400, {"error": "json"})
        mac = str(b.get("mac") or "").upper()
        if u.path == "/api/cmd":
            cmd = b.get("cmd")
            if not isinstance(cmd, dict) or cmd.get("c") not in ALLOWED:
                return self.send(400, {"error": "cmd"})
            if mac and not MAC_RE.match(mac):
                return self.send(400, {"error": "mac"})
            if not mac and cmd.get("c") != "gs":
                return self.send(400, {"error": "mac"})
            send_cmd(mac, cmd)
            return self.send(200, {"ok": True})
        if not MAC_RE.match(mac):
            return self.send(400, {"error": "mac"})
        if u.path == "/api/name":
            names = {"title": clean_name(b.get("title")),
                     "in": [clean_name(x) for x in (b.get("in") or [])][:8],
                     "out": [clean_name(x) for x in (b.get("out") or [])][:8]}
            devices.update_one({"_id": mac}, {"$set": {"names": names}})
            broadcast({"type": "devices", "devices": all_devices()})
            return self.send(200, {"ok": True})
        if u.path == "/api/forget":  # 목록에서 지우기 (다시 켜지면 다시 나타남)
            devices.delete_one({"_id": mac})
            broadcast({"type": "devices", "devices": all_devices()})
            return self.send(200, {"ok": True})
        return self.send(404, {"error": "not found"})

    def events(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Accel-Buffering", "no")
        self.end_headers()
        q = queue.Queue(maxsize=500)
        with clients_lock:
            clients.add(q)
        try:
            self.wfile.write(b"retry: 3000\n\n")
            self.wfile.flush()
            while True:
                try:
                    line = q.get(timeout=20)
                    self.wfile.write(f"data: {line}\n\n".encode("utf-8"))
                except queue.Empty:
                    self.wfile.write(b": ping\n\n")
                self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        finally:
            with clients_lock:
                clients.discard(q)


def main():
    mq.connect_async("127.0.0.1", int(ENV.get("MQTT_PORT", "1883")), 60)
    mq.loop_start()
    threading.Thread(target=watch_online, daemon=True).start()
    srv = ThreadingHTTPServer(("127.0.0.1", HTTP_PORT), Api)
    srv.daemon_threads = True
    log(f"i2r 백엔드 시작: 127.0.0.1:{HTTP_PORT}, 그룹 토픽 i2r/<그룹>/#")
    srv.serve_forever()


if __name__ == "__main__":
    main()

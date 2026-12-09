"""가상 Otto 로봇 한 대.

실제 Otto 펌웨어(standalone/i2r-otto, i2r.link 2.4)의 ot 명령과 같은 규칙으로 MQTT에 답한다.
모터는 없고, 지금 하는 동작과 남은 시간만 기억한다. 움직이는 모습은 화면(web/otto.html)이
web/otto/interpreter.js 로 그린다.

  토픽, 봉투, 접속 순서, 받는 순서는 board.py(가상 PLC)와 같다 (protocol.md 1~3장).
  ot      {"c":"ot","m":이로봇,"a":"wf","du":2,"sp":100}
          a: wf wb wl wr sf sb sl sr rf rb rl rr dn dl dr pt od stop pose (hip, feet는 없음 → bad_action)
          du: 없으면 2초, 0 이하면 stop까지 계속, 30초까지. sp: 없으면 100, 40~200으로 자름
          답 {"c":"ot","m":이로봇,"a":"wf","ok":1}. 같은 동작이 다시 오면 시간과 속도만 바꾸고 답하지 않는다
          pose: {"a":"pose","yl","yr","fl","fr"} 모터를 바로 정한다 (standalone 0.1.12 clip.h 와 같다).
                yl 55~180, yr 0~135, fl/fr -400~400 으로 자름. 숫자가 아니면 bad_v. 답은 시작할 때 한 번.
                0.5초 동안 새 pose 가 없으면 발 0, 2초면 pose 를 끝낸다
  om      내 동작: save(n 1~8, tx, p, e, k=[[ms,yl,yr,fl,fr],..]) play(n, rp) list del(n). 답 {"c":"om","a",..,"ok"}
          재생이 끝나면 {"c":"om","a":"end","n"}. 저장은 메모리에만 (시뮬레이터를 끄면 사라짐)
  gs      상태 {"m","t":"i2r-otto","e","a":지금 동작(없으면 ""),"left":남은 초(계속이면 -1)}
  그 밖의 Otto 명령(oc, ol, lm, ak, gm, ck, rd, sk, mu, os)은 가상 로봇에 없어서 err unknown
"""

import json
import threading
import time
import collections

import paho.mqtt.client as mqtt

from board import IGNORE_SEC, MSG_MAX, PROTOCOL_VERSION

SIM_VERSION = "sim-otto-0.1.0"
ACTIONS = ("wf", "wb", "wl", "wr", "sf", "sb", "sl", "sr", "rf", "rb", "rl", "rr", "dn", "dl", "dr", "pt", "od")
SPEED_ACTIONS = ("wf", "wb", "rf", "rb")
POSE_LIM = {"yl": (55, 180), "yr": (0, 135), "fl": (-400, 400), "fr": (-400, 400)}  # OttoI2R 기구 한계
POSE_FEET_SEC, POSE_END_SEC = 0.5, 2.0
CLIP_SLOTS, CLIP_MAX_KEYS, CLIP_MAX_MS, CLIP_MAX_REPEAT = 8, 200, 60000, 100
DU_DEFAULT, DU_MAX = 2, 30
SP_DEFAULT, SP_MIN, SP_MAX = 100, 40, 200
HEARTBEAT_SEC = 30.0


def _num(x, default):
    # 펌웨어의 doc["du"] | 기본값 과 같다: 숫자가 아니면 기본값
    if isinstance(x, bool) or not isinstance(x, (int, float)):
        return default
    return int(x)


def _is_num(x):
    return isinstance(x, (int, float)) and not isinstance(x, bool)


def _clip_title(t):
    t = str(t or "").replace("\r", " ").replace("\n", " ").strip()
    b = t.encode("utf-8")[:60]
    return b.decode("utf-8", "ignore")


class VirtualOtto:
    def __init__(self, index, mac, group, server, port=1883, user=None, password=None, log=None):
        self.index = index
        self.mac = mac
        self.group = group
        self.kind = "i2r-otto"
        self.server = server
        self.port = port
        self.topic_in = f"i2r/{group}/in"
        self.topic_out = f"i2r/{group}/out"
        self.log = log or (lambda *a: None)
        self.hist_rx = collections.deque(maxlen=8)
        self.hist_tx = collections.deque(maxlen=8)
        self.action = ""          # 지금 하는 동작 ("" = 멈춤)
        self.until = 0.0          # 이 시각에 멈춤 (0 = 계속)
        self.endless = False
        self.speed = SP_DEFAULT
        self.started_at = 0.0     # 지금 동작을 시작한 시각 (화면이 미리보기와 맞추는 데 씀)
        self.seq = 0              # 동작이 바뀔 때마다 1씩 (화면이 새 동작을 알아챔)
        self.pose = {"yl": 90, "yr": 90, "fl": 0, "fr": 0}
        self.pose_at = 0.0
        self.clips = {}           # n → {"tx", "k"}  (메모리에만)
        self.rx_clip = None       # 받는 중인 조각 {"n","tx","k","next"}
        self.clip_n = 0
        self.connected = False
        self.connected_at = 0.0
        self.last_state_time = 0.0
        self.lock = threading.RLock()
        self.cli = self._new_client(user, password)

    def _new_client(self, user, password):
        cli = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=self.mac)
        if user:
            cli.username_pw_set(user, password or "")
        cli.will_set(self.topic_out, json.dumps({"c": "lw", "fr": self.mac, "on": 0}), qos=0, retain=False)
        cli.on_connect = self._on_connect
        cli.on_disconnect = self._on_disconnect
        cli.on_message = self._on_message
        cli.reconnect_delay_set(min_delay=2, max_delay=30)
        return cli

    def move(self, server, port, group, user=None, password=None):
        self.stop()
        with self.lock:
            self.connected = False
            self.server, self.port, self.group = server, port, group
            self.topic_in = f"i2r/{group}/in"
            self.topic_out = f"i2r/{group}/out"
            self.cli = self._new_client(user, password)
        self.start()

    def start(self):
        self.cli.connect_async(self.server, self.port, keepalive=30)
        self.cli.loop_start()

    def stop(self):
        if self.connected:
            self._send({"c": "lw", "on": 0})
            time.sleep(0.2)
        self.cli.disconnect()
        self.cli.loop_stop()

    def snapshot(self):
        with self.lock:
            now = time.time()
            return {"index": self.index, "mac": self.mac, "kind": self.kind, "connected": self.connected,
                    "a": self.action, "sp": self.speed, "endless": self.endless, "seq": self.seq,
                    "pose": dict(self.pose), "clip": self.clip_n if self.action == "clip" else 0,
                    "clips": [{"n": n, "tx": c["tx"], "k": len(c["k"]), "ms": c["k"][-1][0]} for n, c in sorted(self.clips.items())],
                    "elapsed": round(now - self.started_at, 2) if self.action else 0,
                    "left": -1 if (self.action and self.endless) else (max(0.0, round(self.until - now, 1)) if self.action else 0),
                    "rx": list(self.hist_rx), "tx": list(self.hist_tx),
                    "topic_in": self.topic_in, "topic_out": self.topic_out}

    def tick(self):
        now = time.time()
        with self.lock:
            if self.action == "pose":
                quiet = now - self.pose_at
                if quiet > POSE_END_SEC:
                    self._halt()
                    self._send_state()
                elif quiet > POSE_FEET_SEC:
                    self.pose["fl"] = self.pose["fr"] = 0
            elif self.action == "clip" and not self.endless and now >= self.until:
                n = self.clip_n
                self._halt()
                self._om_reply("end", n, True)
                self._send_state()
            elif self.action and not self.endless and now >= self.until:
                self._halt()
                self._send_state()
            if self.connected and now - self.last_state_time >= HEARTBEAT_SEC:
                self._send_state()

    # ---- MQTT ----
    def _on_connect(self, client, userdata, flags, reason_code, properties):
        if reason_code.is_failure:
            self.log(self, "info", f"접속 실패: {reason_code}")
            return
        with self.lock:
            self.connected = True
            self.connected_at = time.time()
        client.subscribe(self.topic_in, qos=0)
        self.log(self, "info", f"접속됨 {self.server}:{self.port}")
        self._send({"c": "lw", "on": 1})
        self._send({"c": "hello", "t": self.kind, "pv": PROTOCOL_VERSION, "ver": SIM_VERSION, "sim": 1})
        with self.lock:
            self._send_state()

    def _on_disconnect(self, client, userdata, flags, reason_code, properties):
        with self.lock:
            self.connected = False
        self.log(self, "info", f"끊김 ({reason_code})")

    def _on_message(self, client, userdata, msg):
        # protocol.md 3장의 순서 그대로 (board.py와 같다)
        raw = msg.payload
        if time.time() - self.connected_at < IGNORE_SEC:
            return
        if len(raw) > MSG_MAX:
            self._err("?", "too_long", None)
            return
        try:
            j = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            return
        if not isinstance(j, dict) or j.get("fr") == self.mac:
            return
        c, m, mid = j.get("c"), j.get("m"), j.get("id")
        if c in (None, "lw", "hello", "err"):
            return
        if c == "gs":
            if m in (None, "*", self.mac):
                self._rx(raw.decode("utf-8"))
                with self.lock:
                    self._send_state(mid)
            return
        if m is None or (m != "*" and m != self.mac):
            return
        self._rx(raw.decode("utf-8"))
        if c == "ot":
            self._cmd_ot(j, mid)
        elif c == "om":
            self._cmd_om(j, mid)
        else:
            self._err(c, "unknown", mid)

    def _cmd_ot(self, j, mid):
        a = j.get("a")
        with self.lock:
            if a == "stop":
                self._halt()
                self._ack("stop", True, mid=mid)
                self._send_state()
                return
            if a == "pose":
                self._cmd_pose(j, mid)
                return
            if a not in ACTIONS:
                self._ack(str(a), False, "bad_action", mid)
                return
            du = _num(j.get("du"), DU_DEFAULT)
            sp = _num(j.get("sp"), SP_DEFAULT)
            endless = du <= 0
            if not endless:
                du = max(1, min(DU_MAX, du))
            self.speed = max(SP_MIN, min(SP_MAX, sp))
            now = time.time()
            if a == self.action:
                # 같은 동작이 다시 오면 시간과 속도만 바꾸고 답하지 않는다 (펌웨어 Otto::command)
                self.endless = endless
                self.until = 0.0 if endless else now + du
                return
            self.action = a
            self.endless = endless
            self.until = 0.0 if endless else now + du
            self.started_at = now
            self.seq += 1
            self._ack(a, True, mid=mid)
            self._send_state()

    def _cmd_pose(self, j, mid):
        starting = self.action != "pose"
        p = {"yl": 90, "yr": 90, "fl": 0, "fr": 0} if starting else dict(self.pose)
        for k, (lo, hi) in POSE_LIM.items():
            if k not in j:
                continue
            if not _is_num(j[k]):
                self._ack("pose", False, "bad_v", mid)
                return
            p[k] = max(lo, min(hi, int(round(j[k]))))
        if starting:
            self._halt()
            self.action = "pose"
            self.endless = True
            self.started_at = time.time()
            self.seq += 1
        self.pose = p
        self.pose_at = time.time()
        if starting:
            self._ack("pose", True, mid=mid)
            self._send_state()

    def _om_reply(self, a, n, ok, err=None, mid=None, extra=None):
        r = {"c": "om", "m": self.mac, "a": a}
        if n:
            r["n"] = n
        r["ok"] = 1 if ok else 0
        if err:
            r["err"] = err
        if extra:
            r.update(extra)
        if mid is not None:
            r["id"] = mid
        self._send(r)

    def _cmd_om(self, j, mid):
        a = j.get("a")
        n = j.get("n")
        n = n if (isinstance(n, int) and not isinstance(n, bool) and 1 <= n <= CLIP_SLOTS) else 0
        with self.lock:
            if a == "save":
                self._om_save(j, n, mid)
            elif a == "play":
                if not n:
                    return self._om_reply("play", 0, False, "bad_n", mid)
                rp = max(0, min(CLIP_MAX_REPEAT, _num(j.get("rp"), 1)))
                self._halt()
                if n not in self.clips:
                    return self._om_reply("play", n, False, "no_clip", mid)
                last = max(self.clips[n]["k"][-1][0], 20) / 1000.0
                now = time.time()
                self.action, self.clip_n, self.started_at = "clip", n, now
                self.endless = rp == 0
                self.until = 0.0 if rp == 0 else now + last * rp
                self.seq += 1
                self._om_reply("play", n, True, mid=mid)
                self._send_state()
            elif a == "list":
                ls = [{"n": k, "tx": c["tx"], "k": len(c["k"]), "ms": c["k"][-1][0]} for k, c in sorted(self.clips.items())]
                self._om_reply("list", 0, True, mid=mid, extra={"ls": ls})
            elif a == "del":
                if not n:
                    return self._om_reply("del", 0, False, "bad_n", mid)
                if self.action == "clip" and self.clip_n == n:
                    self._halt()
                self.clips.pop(n, None)
                self._om_reply("del", n, True, mid=mid)
            else:
                self._om_reply(str(a), 0, False, "bad_action", mid)

    def _om_save(self, j, n, mid):
        # 펌웨어 clip.h 의 clipSave 와 같은 검사
        if not n:
            return self._om_reply("save", 0, False, "bad_n", mid)
        part = _num(j.get("p"), 0)
        end = bool(_num(j.get("e"), 0))
        if part == 0:
            self.rx_clip = {"n": n, "tx": _clip_title(j.get("tx")), "k": [], "next": 0}
        rx = self.rx_clip
        if not rx or rx["n"] != n or rx["next"] != part:
            self.rx_clip = None
            return self._om_reply("save", n, False, "bad_part", mid)
        ks = j.get("k") if isinstance(j.get("k"), list) else []
        for k in ks:
            if not isinstance(k, list) or len(k) != 5 or len(rx["k"]) >= CLIP_MAX_KEYS:
                self.rx_clip = None
                return self._om_reply("save", n, False, "too_long" if len(rx["k"]) >= CLIP_MAX_KEYS else "bad_v", mid)
            if not all(_is_num(x) for x in k):
                self.rx_clip = None
                return self._om_reply("save", n, False, "bad_v", mid)
            ms = int(round(k[0]))
            prev = rx["k"][-1][0] if rx["k"] else 0
            if ms < 0 or ms > CLIP_MAX_MS or (rx["k"] and ms < prev) or (not rx["k"] and ms != 0):
                self.rx_clip = None
                return self._om_reply("save", n, False, "bad_v", mid)
            vals = [ms]
            for x, key in zip(k[1:], ("yl", "yr", "fl", "fr")):
                lo, hi = POSE_LIM[key]
                vals.append(max(lo, min(hi, int(round(x)))))
            rx["k"].append(vals)
        rx["next"] += 1
        if not end:
            return self._om_reply("save", n, True, mid=mid)
        self.rx_clip = None
        if not rx["k"]:
            return self._om_reply("save", n, False, "bad_v", mid)
        if self.action == "clip" and self.clip_n == n:
            self._halt()
        self.clips[n] = {"tx": rx["tx"], "k": rx["k"]}
        self._om_reply("save", n, True, mid=mid)

    def _halt(self):
        if self.action:
            self.action = ""
            self.endless = False
            self.until = 0.0
            self.seq += 1

    def _rx(self, text):
        self.hist_rx.appendleft({"t": time.strftime("%H:%M:%S"), "text": text})
        self.log(self, "rx", text)

    def _state(self):
        now = time.time()
        left = -1 if (self.action and self.endless) else (max(0, int(round(self.until - now))) if self.action else 0)
        return {"m": self.mac, "t": self.kind, "e": self.group, "a": self.action, "left": left}

    def _send_state(self, mid=None):
        s = self._state()
        if mid is not None:
            s["id"] = mid
        self._send(s)
        self.last_state_time = time.time()

    def _ack(self, a, ok, err=None, mid=None):
        r = {"c": "ot", "m": self.mac, "a": a, "ok": 1 if ok else 0}
        if err:
            r["err"] = err
        if mid is not None:
            r["id"] = mid
        self._send(r)

    def _err(self, re_cmd, code, mid):
        e = {"c": "err", "m": self.mac, "re": re_cmd, "code": code}
        if mid is not None:
            e["id"] = mid
        self._send(e)

    def _send(self, j):
        j["fr"] = self.mac
        text = json.dumps(j, ensure_ascii=False, separators=(",", ":"))
        if not self.cli.is_connected():
            return
        self.cli.publish(self.topic_out, text, qos=0, retain=False)
        self.hist_tx.appendleft({"t": time.strftime("%H:%M:%S"), "text": text})
        self.log(self, "tx", text)

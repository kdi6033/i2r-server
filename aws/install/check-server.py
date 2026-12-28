#!/usr/bin/env python3
"""PC 에서 내 아마존 서버를 바깥에서 점검한다 (setup-server.ps1, connect-board.ps1 이 부름).

  python check-server.py <server.env>            서버 점검: HTTPS(인증서 검증), 앱 접속키, MQTT 익명 거절, 계정 주고받기
  python check-server.py <server.env> --board    보드 확인: 그룹의 보드에 gs 를 묻고 답을 기다림

비밀 값(비밀번호, 접속키)은 찍지 않는다. 끝 코드 0 = 모두 통과.
필요한 것: paho-mqtt (python -m pip install "paho-mqtt>=2.0")
"""
import json
import ssl
import sys
import threading
import time
import urllib.error
import urllib.request

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print('paho-mqtt 가 없습니다: python -m pip install "paho-mqtt>=2.0"')
    sys.exit(2)

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")


def load_env(path):
    env = {}
    for line in open(path, encoding="utf-8"):
        if "=" in line and not line.startswith("#"):
            k, v = line.strip().split("=", 1)
            env[k.strip()] = v.strip().strip('"')
    return env


ENV = load_env(sys.argv[1])
IP, PORT, GROUP = ENV["SERVER"], int(ENV.get("MQTT_PORT", "1883")), ENV["GROUP"]
results = []


def check(name, ok, info=""):
    results.append(ok)
    print(f"{'통과' if ok else '실패'}|{name}|{info}")


def client(cid, user=True):
    try:
        c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid)
    except AttributeError:
        c = mqtt.Client(client_id=cid)
    if user:
        c.username_pw_set(ENV["MQTT_USER"], ENV["MQTT_PASS"])
    return c


def http(path, cookie=False):
    h = {"Cookie": "i2rk=" + ENV["ACCESS_KEY"]} if cookie else {}
    try:
        with urllib.request.urlopen(urllib.request.Request(f"https://{IP}{path}", headers=h),
                                    context=ssl.create_default_context(), timeout=15) as r:
            return r.status
    except urllib.error.HTTPError as e:
        return e.code
    except Exception as e:  # 인증서 오류, 시간 초과
        return f"{type(e).__name__}"


def server_checks():
    s = http("/"); check("HTTPS (인증서 검증 포함)", s == 200, s)
    s = http("/api/me"); check("앱: 접속키 없이 거절", s == 401, s)
    s = http("/api/me", cookie=True); check("앱: 접속키로 접속", s == 200, s)

    rc = {}
    a = client("pc-check-anon", user=False)
    a.on_connect = lambda c, u, f, r, p=None: rc.setdefault("anon", str(r))
    try:
        a.connect(IP, PORT, 10); a.loop_start(); time.sleep(3); a.loop_stop()
    except Exception as e:
        rc["anon"] = type(e).__name__
    check("MQTT 익명 거절", rc.get("anon") not in ("0", "Success"), rc.get("anon"))

    got = threading.Event()
    c = client("pc-check")
    c.on_connect = lambda cl, u, f, r, p=None: (rc.setdefault("user", str(r)), cl.subscribe(f"i2r/{GROUP}/check"))
    c.on_message = lambda cl, u, m: got.set() if m.payload == b"pc-check" else None
    try:
        c.connect(IP, PORT, 10); c.loop_start(); time.sleep(2)
        c.publish(f"i2r/{GROUP}/check", "pc-check"); got.wait(5); c.loop_stop()
    except Exception as e:
        rc["user"] = type(e).__name__
    check("MQTT 계정 접속", rc.get("user") in ("0", "Success"), rc.get("user"))
    check("MQTT 내 그룹 주고받기", got.is_set())


def board_check():
    answers = {}
    c = client("pc-board-check")

    def on_msg(cl, u, m):
        try:
            d = json.loads(m.payload)
        except Exception:
            return
        if d.get("c") == "gs" and d.get("time"):   # 켜질 때 보내는 짧은 gs(시각 없음)는 건너뛰고 질문에 대한 답만
            answers[d.get("m", "?")] = d
    c.on_connect = lambda cl, u, f, r, p=None: cl.subscribe(f"i2r/{GROUP}/out")
    c.on_message = on_msg
    c.connect(IP, PORT, 10); c.loop_start(); time.sleep(2)
    for _ in range(18):  # 보드가 막 다시 켜지는 중이거나 MQTT 접속을 다시 시도하는 중일 수 있어 90초까지 묻는다
        c.publish(f"i2r/{GROUP}/in", json.dumps({"c": "gs"}))
        time.sleep(5)
        if answers:
            break
    c.loop_stop()
    for mac, d in answers.items():
        print(f"보드|{mac}|{d.get('t', '')} {d.get('ver', '')} 시각 {d.get('time', '')}")
    check("보드가 내 서버에서 답함", bool(answers), f"{len(answers)}대")


if "--board" in sys.argv:
    board_check()
else:
    server_checks()
print(f"합계|{sum(results)}/{len(results)}")
sys.exit(0 if all(results) else 1)

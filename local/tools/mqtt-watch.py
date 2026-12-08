"""mqtt-watch.py: 허브(i2r-05) MQTT 서버로 오가는 메시지를 실시간으로 보여 준다.

    python mqtt-watch.py                       # i2r-hub.local, 그룹 local
    python mqtt-watch.py --host 192.168.0.10   # 이름을 못 찾으면 IP로
    python mqtt-watch.py --gs                  # 시작할 때 모든 보드에 상태 요청 한 번
    python mqtt-watch.py --mac FF              # MAC 끝이 FF인 보드 메시지만
    python mqtt-watch.py --log watch.txt       # 화면과 함께 파일에도 적기

필요한 것: Python 3.8 이상, paho-mqtt 2.x  (python -m pip install "paho-mqtt>=2.0")
끄기: Ctrl+C

읽기만 한다 (--gs를 줄 때만 상태 요청 하나를 보낸다). 보드를 움직이는 명령은 보내지 않는다.
"""
import argparse
import json
import sys
import time
import uuid

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print('paho-mqtt가 없습니다. 먼저 설치하세요:  python -m pip install "paho-mqtt>=2.0"')
    sys.exit(1)

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")  # Windows 창에서 한글이 깨지지 않게

# 보드 표시 이름: "i2r-03 EEFF" (hello나 상태에서 배운다)
kinds = {}


def label(mac):
    if not mac:
        return "?"
    tail = mac.replace(":", "")[-4:].upper()
    return f"{kinds.get(mac.upper(), '보드')} {tail}"


def describe(topic_dir, d):
    """메시지를 한 줄 설명으로 (사람이 읽기 쉽게)"""
    c = d.get("c")
    fr = d.get("fr") or d.get("m")
    if topic_dir == "out":
        if c is None:
            s = f"상태  입력 {d.get('in')}  출력 {d.get('out')}"
            if "temp" in d:
                s += f"  {d['temp']}°C"
            if "humi" in d:
                s += f"  {d['humi']}%"
            if "id" in d:
                s += f"  (요청 {d['id']}의 답)"
            return label(fr), s
        if c == "hello":
            return label(fr), f"hello  {d.get('t')} 펌웨어 {d.get('ver')}  입력 {d.get('in')} 출력 {d.get('out')}"
        if c == "lw":
            return label(fr), "연결됨" if d.get("on") == 1 else "끊김 (유언)"
        if c == "err":
            return label(fr), f"오류  {d.get('re')} → {d.get('code')}"
        if d.get("o") == "list":
            return label(fr), f"{c} 목록 한 줄"
        return label(fr), c
    # in: 허브, 다른 보드가 보내는 명령
    to = d.get("m")
    who = "모든 보드" if to in (None, "*") else label(to)
    sender = f" (보낸 보드 {label(d['fr'])})" if d.get("fr") else ""
    if c == "so":
        return who, f"출력 {d.get('n', 0) + 1} {'켜기' if d.get('v') else '끄기'}{sender}"
    if c == "st":
        return who, "시간 맞추기"
    if c == "gs":
        return who, "상태 요청"
    return who, f"{c} {d.get('o', '')}".strip() + sender


def main():
    ap = argparse.ArgumentParser(description="허브 MQTT 메시지 보기")
    ap.add_argument("--host", default="i2r-hub.local", help="허브 주소 (기본 i2r-hub.local)")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--group", default="local", help="그룹 (기본 local)")
    ap.add_argument("--gs", action="store_true", help="시작할 때 모든 보드에 상태 요청")
    ap.add_argument("--mac", default="", help="이 글자로 끝나는 MAC의 메시지만 (예: FF)")
    ap.add_argument("--raw", action="store_true", help="설명 없이 원래 JSON만")
    ap.add_argument("--log", default="", help="파일에도 적기")
    a = ap.parse_args()
    log = open(a.log, "a", encoding="utf-8") if a.log else None
    flt = a.mac.replace(":", "").upper()

    def out(line):
        print(line, flush=True)
        if log:
            log.write(line + "\n")
            log.flush()

    def on_connect(c, u, flags, rc, props=None):
        if rc != 0:
            out(f"[접속 실패] {rc}")
            return
        out(f"[접속] {a.host}:{a.port}  구독 i2r/{a.group}/#   (끄기: Ctrl+C)")
        c.subscribe(f"i2r/{a.group}/#")
        if a.gs:
            c.publish(f"i2r/{a.group}/in", json.dumps({"c": "gs"}))

    def on_disconnect(c, u, flags, rc, props=None):
        out("[끊김] 다시 접속합니다...")

    def on_message(c, u, m):
        t = time.strftime("%H:%M:%S") + f".{int(time.time() * 1000) % 1000:03d}"
        direction = m.topic.rsplit("/", 1)[-1]
        text = m.payload.decode("utf-8", "replace")
        try:
            d = json.loads(text)
        except ValueError:
            out(f"{t}  {direction:3}  {text}")
            return
        if not isinstance(d, dict):
            return
        if d.get("c") == "hello" and d.get("fr"):
            kinds[d["fr"].upper()] = d.get("t", "보드")
        elif d.get("t") and d.get("fr"):
            kinds.setdefault(d["fr"].upper(), d["t"])
        macs = [x.replace(":", "").upper() for x in (d.get("fr"), d.get("m")) if isinstance(x, str)]
        if flt and not any(x.endswith(flt) for x in macs):
            return
        if a.raw:
            out(f"{t}  {direction:3}  {text}")
            return
        who, what = describe(direction, d)
        out(f"{t}  {direction:3}  {who:14}  {what}")
        out(f"{'':17}{text}")

    cl = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="i2r-watch-" + uuid.uuid4().hex[:6])
    cl.on_connect, cl.on_disconnect, cl.on_message = on_connect, on_disconnect, on_message
    cl.reconnect_delay_set(1, 10)
    try:
        cl.connect(a.host, a.port, 30)
    except OSError as e:
        out(f"[접속 실패] {a.host}:{a.port} ({e}). 허브와 같은 Wi-Fi인지 보고, 안 되면 --host 에 허브 IP를 넣으세요.")
        sys.exit(1)
    try:
        cl.loop_forever()
    except KeyboardInterrupt:
        out("[끝]")
    finally:
        cl.disconnect()
        if log:
            log.close()


if __name__ == "__main__":
    main()

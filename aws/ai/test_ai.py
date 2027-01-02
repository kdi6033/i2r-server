#!/usr/bin/env python3
"""온도 AI 시험. 가상 보드(sim/board.py)와 가짜 방을 빠른 시계로 며칠 돌린다.

  python test_ai.py                          PC 안에서만 (서버, 인터넷 필요 없음)
  python test_ai.py --mqtt test.mosquitto.org  진짜 MQTT 를 거쳐 규칙 넣기까지

실제 보드, 실제 서버는 건드리지 않는다.
"""
import json
import os
import random
import sys
import time as real_time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "..", "sim")]
import board as sim_board          # noqa: E402
import i2r_ai as ai                # noqa: E402

CFG = {"_id": "temp-test", "kind": "temp", "mac": "02:00:00:00:00:01", "out": 3, "target": 20.0, "tol": 0.5,
       "pref": 3, "watt": 1500, "pyeong": 5, "lat": 0.0, "lon": 0.0, "auto": True}
RESULT = []


def check(name, ok, info=""):
    RESULT.append(bool(ok))
    print("통과" if ok else "실패", "|", name, "|", info, flush=True)


class Clock:
    """board.py 의 time 대신 쓰는 빠른 시계"""
    def __init__(self, t):
        self.t = t

    def time(self):
        return self.t

    def sleep(self, s):
        pass

    def __getattr__(self, k):
        return getattr(real_time, k)


class NowThread:
    """목록을 보내는 스레드를 그 자리에서 실행"""
    def __init__(self, target=None, args=(), daemon=None):
        self.f = lambda: target(*args)

    def start(self):
        self.f()


class Wire:
    """MQTT 대신: 보드가 보낸 것을 바로 받는다"""
    def __init__(self):
        self.got = []

    def is_connected(self):
        return True

    def publish(self, topic, text, **kw):
        self.got.append(json.loads(text))


class Msg:
    def __init__(self, d):
        self.payload = json.dumps(d).encode()


class Link:
    def __init__(self, boards):
        self.boards, self.drop = boards, lambda c: False

    def send(self, cmd):
        if not self.drop(cmd):
            for b in self.boards:
                b._on_message(None, None, Msg(cmd))

    def pause(self, s):
        pass

    def ask(self, cmd, match):
        for b in self.boards:
            b.cli.got.clear()
        self.send(cmd)
        return [d for b in self.boards for d in b.cli.got if match(d)]


class Store:
    def __init__(self, cfgs, outside):
        self.c, self.outside = cfgs, outside
        self.s, self.r, self.days = {}, {}, []

    def configs(self):
        return self.c

    def state(self, i):
        return dict(self.s.get(i, {}))

    def set_state(self, i, **kw):
        self.s.setdefault(i, {}).update(kw)

    def records(self, mac, field, out, a, b):
        return [(t, v, o[out]) for t, v, o in self.r.get(mac, []) if a <= t < b]

    def condition(self, cfg, a, b, past=None):
        return self.outside(np.arange(a, b, 60) + 30)

    def save(self, d):
        self.days.append(d)

    def errors(self, i):
        return [d["err"] for d in self.days if d["job"] == i and d.get("err")][-14:]


class World:
    """가짜 방 + 가상 보드 + 서버 제어(Control). 5초씩 진행한다."""
    T0 = 1_800_025_200          # 한국 시각 0시

    def __init__(self, a=0.001, b=0.045, lag=3, outside=None, cfg=None, guard=True):
        self.clock = Clock(float(self.T0))
        sim_board.time = self.clock
        sim_board.threading = type("T", (), {"Thread": NowThread, "RLock": __import__("threading").RLock})
        self.cfg = cfg or dict(CFG)
        self.b = sim_board.VirtualBoard(1, self.cfg["mac"], "test", "x")
        self.b.cli = Wire()
        self.b.connected = True
        self.b.cal = {"temp": 0.0, "humi": 0.0}
        self.b.temp = 19.7
        self.room, self.a, self.pw, self.lag = 19.7, a, b, lag
        out = outside or (lambda t: 2 + 5 * np.sin((np.asarray(t) - self.T0 - 9 * 3600) / 86400 * 2 * np.pi))
        self.link = Link([self.b])
        self.store = Store([self.cfg], out)
        self.guard = ai.Control(ai.load_job("temp"), self.cfg, self.clock.t) if guard else None
        self.cmds = []
        self.hist = [0] * int(lag * 12 + 1)
        self.runs, self.rests, self.since = [], [], self.clock.t
        self.prev, self.notes, self.last_rec = 0, [], 0
        self.rng = random.Random(1)
        self.stuck = False      # 센서가 멈춘 경우
        self.trace = []

    def go(self, hours):
        n = self.cfg["out"]
        for _ in range(int(hours * 720)):
            self.clock.t += 5
            t = self.clock.t
            self.hist.append(self.b.out[n])
            heat = self.hist.pop(0)
            self.room += (self.a * (float(self.store.outside(t)) - self.room) + self.pw * heat) * 5 / 60
            if not self.stuck:
                self.b.set_temp(self.room + self.rng.gauss(0, 0.02))
            self.b.tick()
            o = self.b.out[n]
            if o != self.prev:
                (self.runs if self.prev else self.rests).append((t - self.since) / 60)
                self.prev, self.since = o, t
            if self.b.cli.got:
                for d in self.b.cli.got:
                    if "c" not in d and "temp" in d:
                        self.record(t, d)
                self.b.cli.got.clear()
            if t - self.last_rec >= 30:
                self.record(t, self.b._state())
            th = self.store.state(self.cfg["_id"]).get("theta")
            if self.guard and th:
                for c in self.guard.tick(t, th):
                    self.cmds.append(c)
                    self.link.send(c)
            self.trace.append(self.room)

    def record(self, t, d):
        self.last_rec = t
        self.store.r.setdefault(self.b.mac, []).append((t, d["temp"], list(d["out"])))
        th = self.store.state(self.cfg["_id"]).get("theta")
        if self.guard and th:
            x = self.guard.update(t, d["temp"], d["out"][self.cfg["out"]], th)
            if x:
                self.notes.append(x)

    def day(self, days=1):
        """5분에 시작해 하루 4번 배우고 0:05 에 적용"""
        for _ in range(days):
            for h in range(4):
                self.go(6)
                ai.run_all(self.store, self.link, self.clock.t, apply_time=h == 3)


def rules(b):
    return [(r["ts"], r["tr"], r["tv"], r["d"], r["du"], r["n"], r["v"]) for r in b.srules]


def test_main():
    w = World()
    w.go(5 / 60)
    w.link.send({"c": "bs", "o": "insert", "m": CFG["mac"], "ts": "temp", "tr": 1, "tv": 35, "d": 0, "du": 0,
                 "ps": [{"m": CFG["mac"], "n": 3, "v": 0}]})
    user = rules(w.b)[0]
    th = ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    check("제어 시작", th == (19.5, 20.0) and len(w.b.srules) == 1, f"ON {th[0]} OFF {th[1]}, 보드에 규칙을 넣지 않음")
    w.day(1)
    d = w.store.days
    check("첫날 앞부분은 배우기만", not any(x["applied"] for x in d[:3]), d[0]["reason"])
    check("하루 뒤 0:05 저절로 적용", d[3]["applied"], d[3]["reason"])
    w.day(4)
    x = w.store.days[-1]
    a, b = x["w"]
    check("a 를 맞게 배움 (정답 0.00100)", abs(a / 0.001 - 1) < 0.1, f"{a:.5f}")
    check("b 를 맞게 배움 (정답 0.0450)", abs(b / 0.045 - 1) < 0.1, f"{b:.4f}")
    check("지연을 맞게 배움 (정답 3분)", abs(x["lag"] - 3) <= 1, f"{x['lag']}분")
    check("손실이 줄다가 멈춤", x["losses"][-1] < x["losses"][0] and x["epochs"] < 1000,
          f"{x['epochs']}에포크, {x['losses'][0]:.2e} -> {x['losses'][-1]:.2e}")
    check("1시간 뒤 예측 오차", x["err"] < 0.15, f"{x['err']}°C")
    check("사용자 규칙은 그대로", user in rules(w.b) and len(w.b.srules) == 1, f"규칙 {len(w.b.srules)}개")
    n_apply = sum(y["applied"] for y in w.store.days)
    check("적용은 하루 한 번", n_apply == 5 and len(w.store.days) == 20, f"20번 배우고 {n_apply}번 적용")
    m = x["metrics"]
    check("방 온도가 목표 범위 안", m["in_range"] > 0.9, f"{m['in_range']:.0%}, 평균 {m['mean']}°C, 켜짐 {m['on_min']}분")
    check("예측한 켜진 시간이 실제와 비슷", abs(w.store.days[-5]["sim"]["on_min"] / m["on_min"] - 1) < 0.1,
          f"예측 {w.store.days[-5]['sim']['on_min']:.0f}분, 실제 {m['on_min']}분")
    check("최대 30분, 최소 5분 쉬기", max(w.runs) <= 31 and min(w.rests[1:]) >= 5,
          f"가장 긴 켜짐 {max(w.runs):.1f}분, 가장 짧은 쉼 {min(w.rests[1:]):.1f}분")
    check("켜기에는 늘 3분 이하의 자동 끄기가 붙음", all(0 < c["d"] <= 180 for c in w.cmds if c["v"]), f"명령 {len(w.cmds)}번")
    # 방이 바뀜
    w.a = 0.0015
    w.day(2)
    a2 = w.store.days[-1].get("w", [0])[0]
    check("추운 방이 천천히 오르는 것은 이상으로 보지 않음", not w.notes, f"알림 {len(w.notes)}번, {w.store.days[-1]['reason']}")
    check("단열이 나빠지면 다시 배움 (정답 0.00150)", abs(a2 / 0.0015 - 1) < 0.1, f"{a2:.5f}")
    check("크게 바뀌었다고 알림", any("크게 바뀌" in (y.get("notice") or "") for y in w.store.days[-8:]))
    return w


def test_cold():
    """추운 날, 힘이 약한 히터: 30분 제한에 걸리고 5분 쉰 뒤 이어서 켜야 한다"""
    w = World(a=0.001, b=0.032, outside=lambda t: 0.0 * np.asarray(t))
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    w.go(24)
    check("추운 날 30분 켜고 5분 쉬기", 29 <= max(w.runs) <= 31 and min(w.rests[1:]) >= 5,
          f"켜짐 최대 {max(w.runs):.1f}분, 쉼 최소 {min(w.rests[1:]):.1f}분")
    late = w.trace[3 * 720:]
    check("추운 날에도 목표 온도에 닿음", max(late) >= 19.9 and min(late) > 19.0 and not w.notes,
          f"{min(late):.1f}~{max(late):.1f}°C, 알림 {len(w.notes)}번")


def test_long():
    """10일. 처음 추정(b 0.050)이 틀렸고(진짜 0.036), 5일째 단열이 나빠진다. 끝까지 멈추지 않아야 한다"""
    w = World(a=0.0008, b=0.036)
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    w.day(4)
    w.a = 0.0012
    w.day(6)
    last = w.trace[-2 * 17280:]
    d = w.store.days[-1]
    check("10일: 틀린 추정, 방이 바뀜에도 계속 동작", not w.notes and min(last) > 19.3 and d["applied"],
          f"알림 {len(w.notes)}번, 마지막 이틀 {min(last):.1f}~{max(last):.1f}°C, a {d['w'][0]:.5f} b {d['w'][1]:.4f}")


def test_window():
    """창문이 열림: 목표에 못 닿음 -> 3번 걸리면 멈추고 알린다"""
    w = World(a=0.004, outside=lambda t: 0.0 * np.asarray(t))
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    w.go(8)
    check("창문이 열리면 3번 뒤 멈추고 알림", len(w.notes) == 1 and w.b.out[3] == 0 and max(w.runs) <= 31,
          f"알림 {len(w.notes)}번, 켜짐 최대 {max(w.runs):.1f}분")


def test_hold():
    """센서가 켜는 온도 근처에서 오르내려도 30분을 넘기지 않고, 꺼지면 5분 쉬어야 한다"""
    w = World(outside=lambda t: 0.0 * np.asarray(t))
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    w.stuck = True
    for i in range(1200):                    # 1분마다 19.6 <-> 19.4
        w.b.set_temp(19.6 if i % 2 else 19.4)
        w.go(1 / 60)
    check("센서가 흔들려도 30분에 끄고 5분 쉼", 29 <= max(w.runs) <= 30.2 and min(w.rests[1:]) >= 5,
          f"켜짐 최대 {max(w.runs):.1f}분, 쉼 최소 {min(w.rests[1:]):.1f}분, {len(w.runs)}번")


def heating(w):
    """히터가 켜질 때까지, 그리고 5분 더"""
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    for _ in range(600):
        if w.prev:
            break
        w.go(1 / 60)
    w.go(5 / 60)
    assert w.prev


def test_lost():
    """서버, 인터넷, 센서, 사람: 어떤 경우에도 히터가 켜진 채로 남지 않아야 한다"""
    w = World()
    heating(w)
    t = w.clock.t
    w.guard = None
    w.go(1)
    off = w.since - t
    check("서버가 멈추면 보드가 3분 안에 끔", w.b.out[3] == 0 and off <= 180, f"{off:.0f}초")
    w = World()
    heating(w)
    t = w.clock.t
    w.link.drop = lambda c: True
    w.go(1)
    off = w.since - t
    check("인터넷이 끊기면 보드가 3분 안에 끔", w.b.out[3] == 0 and off <= 180, f"{off:.0f}초")
    w.link.drop = lambda c: False
    n = len(w.runs)
    w.go(3)
    check("다시 연결되면 이어서 제어", len(w.runs) > n and not w.notes)
    w = World()                              # 명령 셋 중 하나가 사라짐
    w.link.drop = lambda c: c["c"] == "so" and w.rng.random() < 0.33
    heating(w)
    w.go(24)
    check("명령의 1/3 이 사라져도 30분을 넘지 않음", max(w.runs) <= 30.2 and min(w.trace[3 * 720:]) > 19.0,
          f"켜짐 최대 {max(w.runs):.1f}분, 방 {min(w.trace[3 * 720:]):.1f}~{max(w.trace[3 * 720:]):.1f}°C")
    w = World()
    heating(w)
    w.guard = ai.Control(ai.load_job("temp"), w.cfg, w.clock.t)
    t = w.clock.t
    w.go(0.05)
    off = w.since - t
    w.go(0.2)
    check("서버 프로그램이 다시 켜지면 한 번 끄고 5분 쉼", off <= 60 and w.prev and w.rests[-1] >= 5,
          f"{off:.0f}초 뒤 끔, {w.rests[-1]:.1f}분 쉬고 다시 켬")
    w = World()
    heating(w)
    w.go(1 / 60)
    w.guard.update = lambda *a: None         # 온도가 더 오지 않음
    t = w.clock.t
    w.go(0.3)
    check("온도가 오지 않으면 끔", not w.prev and w.since - t <= 300, f"{w.since - t:.0f}초 뒤 끔")
    w = World(outside=lambda t: 0.0 * np.asarray(t))
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    w.stuck = True
    w.b.set_temp(19.7)
    w.go(1 / 60)
    w.link.send({"c": "so", "m": CFG["mac"], "n": 3, "v": 1})     # 사람이 앱에서 시간 없이 켬
    w.go(1)
    check("사람이 켜도 30분에 끔", w.runs and 29 <= max(w.runs) <= 30.7, f"{max(w.runs):.1f}분")
    w = World()
    heating(w)
    ai.stop_job(w.cfg, w.store, w.link)
    w.go(6)
    last = ai.run_all(w.store, w.link, w.clock.t, True)[0]
    check("stop: 끄고, 다시 켜지 않음", not w.prev and len(w.runs) == 1 and not last["applied"])
    w = World()
    w.go(5 / 60)
    w.link.send({"c": "bs", "o": "insert", "m": CFG["mac"], "ts": "temp", "tr": 0, "tv": 18, "d": 0, "du": 0,
                 "ps": [{"m": CFG["mac"], "n": 3, "v": 1}]})
    try:
        ai.start_job(w.cfg, w.store, w.link, w.clock.t)
        check("보드에 켜는 규칙이 있으면 시작하지 않음", False)
    except ValueError as e:
        check("보드에 켜는 규칙이 있으면 시작하지 않음", True, str(e))


def test_bad():
    """나쁜 값, 고장"""
    w = World()
    job = ai.load_job("temp")
    for t in [(99, 99), (-5, 80), (20.2, 20.1), (float("nan"), 20)]:
        try:
            on, off = ai.safe_choice(job, CFG, t)
            ok = 19 <= on < off <= 20.5 and off - on >= 0.499
        except ValueError:
            on, off, ok = "-", "막음", True
        check(f"엉뚱한 값 {t} 막기", ok, f"ON {on} OFF {off}")
    on, off = ai.safe_choice(job, CFG, (19.0, 20.5), (19.5, 20.0))
    check("하루 0.3°C까지만 바뀜", (on, off) == (19.2, 20.3), f"ON {on} OFF {off}")
    try:
        ai.check_config({**CFG, "_id": "b"}, [CFG])
        check("같은 출력을 두 AI 가 못 씀", False)
    except ValueError as e:
        check("같은 출력을 두 AI 가 못 씀", True, str(e))
    # 하나가 고장 나도 다음으로
    w = World()
    w.store.c = [{**CFG, "_id": "a-broken", "kind": "nothing", "out": 2}, w.cfg]
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    w.go(24)
    got = ai.run_all(w.store, w.link, w.clock.t, True)
    check("하나가 실패해도 다음 AI 는 돎", "오류" in got[0]["reason"] and got[1]["applied"], got[0]["reason"])
    # 히터가 고장: b 가 0 에 가까움
    w = World(b=0.002)
    w.go(5 / 60)
    ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    w.guard.hits = -999
    w.go(24)
    got = ai.run_all(w.store, w.link, w.clock.t, True)[0]
    check("히터가 약해지면 적용하지 않고 알림", not got["applied"] and "b=" in got["reason"], got["reason"])


def test_pref():
    """우선순위: 절약이면 덜 켜고, 편안함이면 목표에 가깝게"""
    job = ai.load_job("temp")
    cond, w = np.full(1440, 2.0), np.array([0.001, 0.045])
    r = [ai.best_choice(job, {**CFG, "pref": p}, w, 3, cond) for p in (1, 3, 5)]
    check("절약 <-> 편안함", r[0][1]["on_min"] < r[2][1]["on_min"] and r[0][1]["rmse"] > r[2][1]["rmse"],
          " / ".join(f"{x[0]} {x[1]['on_min']:.0f}분 RMSE {x[1]['rmse']:.2f}" for x in r))


def test_weather():
    j = {"hourly": {"time": [0, 3600, 7200], "temperature_2m": [1.0, 3.0, None]}}
    check("날씨 답 읽기", ai.parse_weather(j) == ([0.0, 3600.0], [1.0, 3.0]))


def test_mqtt(server):
    """진짜 MQTT 서버를 거쳐 가상 보드를 켜고, 이어 주기가 끊기면 보드가 끄는지 본다 (그룹 이름은 무작위)"""
    group = "sim-" + "".join(random.choice("abcdefghjkmnpqrstuvwxyz23456789") for _ in range(8))
    mac = "02:" + ":".join(f"{random.randrange(256):02X}" for _ in range(5))
    cfg = {**CFG, "mac": mac}
    b = sim_board.VirtualBoard(1, mac, group, server)
    b.temp = 18.0
    b.start()
    link = ai.MqttLink(server, 1883, None, None, group)
    job = ai.load_job("temp")
    job.LIMITS = {**job.LIMITS, "rest": 0}   # 시험에서는 쉬기를 기다리지 않는다
    old = ai.LEASE, ai.RENEW, ai.RETRY
    ai.LEASE, ai.RENEW, ai.RETRY = 6, 2, 1
    g = ai.Control(job, cfg, real_time.time())

    def run(sec, control=True):
        end, last = real_time.time() + sec, 0
        while real_time.time() < end:
            b.tick()
            now = real_time.time()
            while not link.box.empty():
                d = link.box.get_nowait()
                if "c" not in d and "temp" in d:
                    g.update(now, d["temp"], d["out"][3], (19.5, 20.0))
            if control and now - last > 0.5:
                last = now
                for c in g.tick(now, (19.5, 20.0)):
                    link.send(c)
            real_time.sleep(0.05)
    try:
        run(7, False)
        link.send({"c": "gs", "m": mac})
        run(12)
        check(f"MQTT({server})로 켜고 이어 주기 (6초짜리를 12초 동안)", b.out[3] == 1)
        run(8, False)
        check("이어 주기가 끊기면 보드가 끔", b.out[3] == 0)
    finally:
        ai.LEASE, ai.RENEW, ai.RETRY = old
        link.close()
        b.stop()


if __name__ == "__main__":
    if "--mqtt" in sys.argv:
        test_mqtt(sys.argv[sys.argv.index("--mqtt") + 1])
    else:
        ai.log = lambda *a: None
        t0 = real_time.time()
        for f in (test_main, test_cold, test_long, test_window, test_hold, test_lost, test_bad, test_pref, test_weather):
            f()
        print(f"({real_time.time() - t0:.0f}초)")
    print(f"결과: {sum(RESULT)}/{len(RESULT)} 통과")
    sys.exit(0 if all(RESULT) else 1)

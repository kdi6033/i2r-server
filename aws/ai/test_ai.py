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
    """가짜 방 + 가상 보드 + 지켜보기(Guard). 5초씩 진행한다."""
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
        self.guard = ai.Guard(ai.load_job("temp"), self.cfg, self.clock.t) if guard else None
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
                 "ps": [{"m": CFG["mac"], "n": 0, "v": 1}]})
    user = rules(w.b)[0]
    th = ai.start_job(w.cfg, w.store, w.link, w.clock.t)
    check("처음 규칙 넣기", th == (19.5, 20.0) and len(w.b.srules) == 3, f"ON {th[0]} OFF {th[1]}")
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
    check("사용자 규칙은 그대로", user in rules(w.b) and len(w.b.srules) == 3, f"규칙 {len(w.b.srules)}개")
    n_apply = sum(y["applied"] for y in w.store.days)
    check("적용은 하루 한 번", n_apply == 5 and len(w.store.days) == 20, f"20번 배우고 {n_apply}번 적용")
    m = x["metrics"]
    check("방 온도가 목표 범위 안", m["in_range"] > 0.9, f"{m['in_range']:.0%}, 평균 {m['mean']}°C, 켜짐 {m['on_min']}분")
    check("예측한 켜진 시간이 실제와 비슷", abs(w.store.days[-5]["sim"]["on_min"] / m["on_min"] - 1) < 0.1,
          f"예측 {w.store.days[-5]['sim']['on_min']:.0f}분, 실제 {m['on_min']}분")
    check("최대 30분, 최소 5분 쉬기", max(w.runs) <= 31 and min(w.rests[1:]) >= 5,
          f"가장 긴 켜짐 {max(w.runs):.1f}분, 가장 짧은 쉼 {min(w.rests[1:]):.1f}분")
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
    def worst(guard, old=False):
        w = World(guard=guard, outside=lambda t: 0.0 * np.asarray(t))
        if old:                              # 2027-01-02 전에 만든 펌웨어: 규칙이 다시 실행되면 타이머를 처음부터 셈
            w.b._already_timed = lambda r, now: False
        w.go(5 / 60)
        ai.start_job(w.cfg, w.store, w.link, w.clock.t)
        w.stuck = True
        rest, off, prev = [], None, 0
        for i in range(1200):                # 6분마다 19.6 <-> 19.4, 1분마다 살펴봄
            w.b.set_temp(19.6 if i // 6 % 2 else 19.4)
            w.go(1 / 60)
            if prev and not w.prev:
                off = w.clock.t
            if w.prev and not prev and off:
                rest.append((w.clock.t - off) / 60)
            prev = w.prev
        return max(w.runs + [(w.clock.t - w.since) / 60 if w.prev else 0]), min(rest, default=0), len(rest)
    (alone, rest, n), (both, _, _), (o_alone, _, _), (o_both, _, _) = (
        worst(False), worst(True), worst(False, True), worst(True, True))
    check("센서가 흔들려도 보드 혼자 30분에 끔", 25 <= alone <= 31, f"{alone:.1f}분 (예전 펌웨어 {o_alone:.0f}분)")
    check("꺼지면 5분쯤 쉼", n > 0 and rest >= 4, f"가장 짧게 쉰 시간 {rest:.0f}분, {n}번")
    check("서버가 함께 지켜봐도 30분에 끔", 25 <= both <= 31, f"{both:.1f}분")
    check("예전 펌웨어도 서버가 30분에 끔", o_alone > 60 and 25 <= o_both <= 31, f"{o_both:.1f}분")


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
    # 규칙이 안 들어가면 끈다
    w.go(5 / 60)
    w.link.drop = lambda c: c.get("o") == "insert"
    w.b.out[3] = 1
    check("규칙을 확인 못 하면 출력 끄기", not ai.apply(job, CFG, (19.5, 20.0), w.link) and w.b.out[3] == 0)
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
    """진짜 MQTT 서버를 거쳐 가상 보드에 규칙을 넣는다 (그룹 이름은 무작위)"""
    group = "sim-" + "".join(random.choice("abcdefghjkmnpqrstuvwxyz23456789") for _ in range(8))
    mac = "02:" + ":".join(f"{random.randrange(256):02X}" for _ in range(5))
    cfg = {**CFG, "mac": mac}
    b = sim_board.VirtualBoard(1, mac, group, server)
    b.temp = 19.7
    b.start()
    link = ai.MqttLink(server, 1883, None, None, group)
    try:
        for _ in range(140):
            b.tick()
            real_time.sleep(0.05)
        job = ai.load_job("temp")
        t = real_time.time()
        ok1 = ai.apply(job, cfg, (19.5, 20.0), link)
        ok2 = ai.apply(job, cfg, (19.4, 20.1), link)
        check(f"MQTT({server})로 규칙 넣고 바꾸기", ok1 and ok2 and len(b.srules) == 2,
              f"규칙 {[r['tv'] for r in b.srules]}, {real_time.time() - t:.0f}초")
    finally:
        link.close()
        b.stop()


if __name__ == "__main__":
    if "--mqtt" in sys.argv:
        test_mqtt(sys.argv[sys.argv.index("--mqtt") + 1])
    else:
        ai.log = lambda *a: None
        t0 = real_time.time()
        for f in (test_main, test_cold, test_long, test_window, test_hold, test_bad, test_pref, test_weather):
            f()
        print(f"({real_time.time() - t0:.0f}초)")
    print(f"결과: {sum(RESULT)}/{len(RESULT)} 통과")
    sys.exit(0 if all(RESULT) else 1)

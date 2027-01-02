#!/usr/bin/env python3
"""i2r AI 공통 틀: 기록 -> 학습(에포크) -> 예측 -> 가장 좋은 설정 -> 보드

제어마다 다른 부분은 jobs/<종류>.py 에 있다 (지금은 temp = 온도/히터). 이 파일은 모든 제어가 같이 쓴다.

  python3 i2r_ai.py add 설정.json    제어 더하기 (mac, out, target ...)
  python3 i2r_ai.py start <제어>     처음 규칙 넣기 (배우기 전 하루 동안 쓸 값)
  python3 i2r_ai.py learn            배우기만 (6:05, 12:05, 18:05, [지금 계산])
  python3 i2r_ai.py run [--dry]      배우고 보드에 적용 (0:05). --dry 는 계산만
  python3 i2r_ai.py watch            늘 켜 둠: 5분 쉰 뒤 다시 켜기, 30분 넘으면 끄기, 알림
  python3 i2r_ai.py status           마지막 결과

보드가 규칙(bs)으로 직접 켜고 끈다. 이 프로그램이 멈춰도 보드는 마지막 규칙으로 동작한다.
필요한 것: python3-numpy, python3-pymongo, python3-paho-mqtt. 비밀 값은 찍지 않는다.
"""
import importlib
import json
import os
import queue
import re
import socket
import sys
import time
import urllib.request

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

MAX_EPOCH = 1000
STOP_WINDOW, STOP_RATE = 10, 0.001   # 10에포크 동안 0.1%도 안 줄면 멈춤
MAX_LAG = 10                         # 장치를 켠 뒤 효과가 나타나기까지 (분)
SMOOTH_MIN = 10                      # 센서가 0.1 단위라 10분씩 묶어서 배운다
KEEP_OLD = 0.7                       # 어제 값 70% + 오늘 값 30%
LEARN_HOURS, APPLY_HOURS = 6, 20     # 배우기, 적용하기에 필요한 기록 (시간)
FRESH_SEC = 120                      # 마지막 기록이 이보다 오래되면 보드가 꺼진 것으로 봄
LOCK_PORT = 47811
MAC_RE = re.compile(r"^[0-9A-F]{2}(:[0-9A-F]{2}){5}$")


def log(*a):
    print(time.strftime("%F %T"), *a, flush=True)


def load_job(kind):
    if not re.fullmatch(r"[a-z0-9_]+", str(kind)):
        raise ValueError(f"제어 종류 이름이 이상합니다: {kind}")
    return importlib.import_module("jobs." + kind)


def check_config(cfg, others=()):
    """설정 검사. 출력 하나는 AI 하나만 맡는다."""
    job = load_job(cfg.get("kind"))
    if not MAC_RE.match(str(cfg.get("mac"))):
        raise ValueError("mac 이 이상합니다")
    if not isinstance(cfg.get("out"), int) or not 0 <= cfg["out"] < 8:
        raise ValueError("out 은 0부터입니다 (출력 4 = 3)")
    for o in others:
        if o["_id"] != cfg["_id"] and (o["mac"], o["out"]) == (cfg["mac"], cfg["out"]):
            raise ValueError(f"출력 {cfg['out'] + 1}번은 이미 '{o['_id']}' 가 쓰고 있습니다")
    lo, hi = job.bounds(cfg)
    if not -40 <= lo < hi <= 100:
        raise ValueError("목표 값이 이상합니다")
    job.score({"on_min": 0, "rmse": 0, "switches": 0, "out_min": 0}, cfg)   # 우선순위 확인
    job.start_w(cfg)
    return job


# ------------------------------------------------------------------ 1. 기록 -> 1분 표
def to_minutes(rows, start, end, gap=300):
    """rows: [(초, 값, 켜짐 0/1)] -> 1분 경계의 값(n+1개)과 1분 동안 켜져 있던 비율(n개)"""
    n = int((end - start) // 60)
    edge = start + 60.0 * np.arange(n + 1)
    nan = np.full(n + 1, np.nan), np.full(n, np.nan)
    if len(rows) < 2:
        return nan
    t = np.array([r[0] for r in rows], float)
    v = np.array([r[1] for r in rows], float)
    u = np.array([r[2] for r in rows], float)
    value = np.interp(edge, t, v, left=np.nan, right=np.nan)
    # 켜짐은 다음 기록까지 그대로라고 보고, 쌓은 시간의 차이로 1분 비율을 구한다
    acc = np.concatenate([[0.0], np.cumsum(u[:-1] * np.diff(t))])
    on = np.diff(np.interp(edge, t, acc)) / 60.0
    # 5분 넘게 기록이 없던 곳은 비운다
    i = np.clip(np.searchsorted(t, edge, side="right") - 1, 0, len(t) - 2)
    bad = (t[i + 1] - t[i] > gap) | np.isnan(value)
    value[bad] = np.nan
    on[bad[:-1] | bad[1:]] = np.nan
    return value, on


def delayed(on, lag):
    return on if lag == 0 else np.concatenate([np.full(lag, np.nan), on[:-lag]])


def windows(x, k):
    """k분 평균 (비어 있는 값이 들어가면 그 묶음도 비움)"""
    c = np.cumsum(np.vstack([np.zeros((1, x.shape[1])), np.nan_to_num(x)]), axis=0)
    b = np.cumsum(np.concatenate([[0], np.isnan(x).any(axis=1)]))
    out = (c[k:] - c[:-k]) / k
    out[b[k:] != b[:-k]] = np.nan
    return out


# ------------------------------------------------------------------ 2. 배우기 (에포크)
def learn(X, Y, w0):
    """경사하강법. 열마다 크기를 맞추고(정규화) 걸음 크기를 정해 발산하지 않는다."""
    scale = np.sqrt((X ** 2).mean(axis=0))
    scale[scale == 0] = 1.0
    Xs, w = X / scale, w0 * scale
    step = 1.0 / np.linalg.eigvalsh(Xs.T @ Xs / len(Y))[-1]
    r = Xs @ w - Y
    delta, losses, first = None, [], 0
    for e in range(MAX_EPOCH):
        if e in (0, 20):                 # 튀는 값의 기준 (Huber). 20에포크 뒤 한 번 더 맞춤
            delta, first = max(1e-3, 4.5 * np.median(np.abs(r))), e
        a = np.abs(r)
        losses.append(float(np.where(a <= delta, r * r / 2, delta * (a - delta / 2)).mean()))
        if e >= 20 + STOP_WINDOW and e - first >= STOP_WINDOW and losses[-1 - STOP_WINDOW] - losses[-1] < STOP_RATE * losses[-1 - STOP_WINDOW]:
            break
        w = w - step * (Xs.T @ np.clip(r, -delta, delta)) / len(Y)
        r = Xs @ w - Y
    return w / scale, losses


def fit(job, cfg, value, on, cond):
    """지연(분)을 0~10으로 바꿔 가며 배우고, 오차가 가장 작은 것을 고른다."""
    dv = np.diff(value)
    door = (on > 0.5) & (dv * job.SIGN < -job.LIMITS["max_jump"])
    best = None
    lag_rows = None
    tables = []
    for lag in range(MAX_LAG + 1):
        X = job.table(value[:-1], delayed(on, lag), cond)
        XY = np.column_stack([X, dv])
        XY[door] = np.nan
        XY = windows(XY, SMOOTH_MIN)
        ok = ~np.isnan(XY).any(axis=1)
        lag_rows = ok if lag_rows is None else lag_rows & ok     # 모든 지연을 같은 시간대로 비교
        tables.append(XY)
    if lag_rows.sum() < 60:
        raise ValueError("쓸 수 있는 기록이 모자랍니다")
    for lag, XY in enumerate(tables):
        XY = XY[lag_rows]
        w, losses = learn(XY[:, :-1], XY[:, -1], job.start_w(cfg))
        err = float(np.abs(XY[:, :-1] @ w - XY[:, -1]).mean())
        if best is None or err < best["fit_err"] * 0.999:
            best = {"w": w, "lag": lag, "losses": losses, "epochs": len(losses), "fit_err": err}
    return best


def hour_error(job, w, lag, value, on, cond):
    """1시간 뒤를 예측했을 때 실제와의 차이 (RMSE)"""
    u = delayed(on, lag)
    errs = []
    for s in range(0, len(on) - 60, 60):
        if np.isnan(value[s:s + 61]).any() or np.isnan(u[s:s + 60]).any():
            continue
        v = value[s]
        for i in range(s, s + 60):
            v += job.change(w, v, cond[i]) + w[-1] * u[i]
        errs.append(v - value[s + 60])
    return float(np.sqrt(np.mean(np.square(errs)))) if errs else None


# ------------------------------------------------------------------ 3. 하루를 미리 돌려 보기
def simulate(job, cfg, w, lag, cond, on_at, off_at):
    """배운 모델로 하루를 돌린다. 30분 제한, 5분 쉬기도 똑같이 넣는다. 후보 여러 개를 한꺼번에."""
    s, lim = job.SIGN, job.LIMITS
    k, n = len(on_at), len(cond)
    v = (on_at + off_at) / 2.0
    seen = np.round(v, 1)
    heat = np.zeros(k, bool)
    limited = np.zeros(k, bool)
    on_m, off_m = np.zeros(k), np.full(k, 99.0)
    wait = np.zeros(k)
    hist = np.zeros((n, k))
    sq, total, switches, hits, outside = (np.zeros(k) for _ in range(5))
    for i in range(n):
        prev, seen = seen, np.round(v, 1)
        reached = s * seen >= s * off_at
        need = s * seen <= s * on_at
        wait = np.where(need & (s * prev > s * on_at) & ~heat, lim["rest"] + 1.0, wait)
        wait = np.maximum(wait - 1, -1)
        turn_on = ~heat & ~reached & ((wait == 0) | (limited & (off_m >= lim["rest"]))
                                      | (need & (off_m > 2 * lim["rest"] + 1)))
        over = heat & (on_m >= lim["max_on"])
        turn_off = heat & (reached | over)
        limited = (limited | (over & ~reached)) & ~turn_on & ~reached
        hits += over & ~reached
        heat = (heat | turn_on) & ~turn_off
        switches += turn_on
        on_m = np.where(heat, on_m + 1, 0)
        off_m = np.where(heat, 0, off_m + 1)
        hist[i] = heat
        u = hist[i - lag] if i >= lag else 0.0
        v = v + job.change(w, v, cond[i]) + w[-1] * u
        sq += (v - cfg["target"]) ** 2
        total += v
        outside += np.abs(v - cfg["target"]) > cfg["tol"]
    return {"on_min": hist.sum(axis=0), "rmse": np.sqrt(sq / n), "mean": total / n,
            "switches": switches, "limit_hits": hits, "out_min": outside}


def choices(job, cfg):
    lo, hi = job.bounds(cfg)
    wmin, wmax = job.LIMITS["width"]
    g = np.round(np.arange(lo, hi + 0.01, 0.1), 1)
    p = [(a, b) for a in g for b in g if wmin - 1e-6 <= job.SIGN * (b - a) <= wmax + 1e-6]
    return np.array([x[0] for x in p]), np.array([x[1] for x in p])


def best_choice(job, cfg, w, lag, cond):
    on_at, off_at = choices(job, cfg)
    sim = simulate(job, cfg, w, lag, cond, on_at, off_at)
    j = job.score(sim, cfg)
    i = int(np.argmin(j))
    return ((float(on_at[i]), float(off_at[i])),
            {"J": round(float(j[i]), 1), **{k: round(float(x[i]), 3) for k, x in sim.items()}})


# ------------------------------------------------------------------ 4. 안전 검사 (모든 제어 공통)
def safe_choice(job, cfg, theta, last=None):
    """범위, 하루 변화량, 폭을 지키게 자른다. 제어 파일이 잘못돼도 여기서 막힌다."""
    on, off = float(theta[0]), float(theta[1])
    if not (np.isfinite(on) and np.isfinite(off)):
        raise ValueError("ON/OFF 값이 숫자가 아닙니다")
    if last:
        d = job.LIMITS["day_change"]
        on = min(max(on, last[0] - d), last[0] + d)
        off = min(max(off, last[1] - d), last[1] + d)
    lo, hi = job.bounds(cfg)
    wmin, wmax = job.LIMITS["width"]
    on, off = min(max(on, lo), hi), min(max(off, lo), hi)
    if job.SIGN * (off - on) < wmin:                 # 폭이 좁으면 켜는 값을 물린다
        on = off - job.SIGN * wmin
    if job.SIGN * (off - on) > wmax:
        on = off - job.SIGN * wmax
    on, off = round(on, 1), round(off, 1)
    if not (lo - 1e-6 <= min(on, off) and max(on, off) <= hi + 1e-6
            and job.SIGN * (off - on) >= wmin - 1e-6):
        raise ValueError(f"안전 범위를 벗어났습니다: ON {on}, OFF {off}")
    return on, off


# ------------------------------------------------------------------ 5. 보드에 넣기
def is_mine(job, cfg, r):
    p = (r.get("ps") or [{}])[0]
    return r.get("ts") == job.FIELD and p.get("n") == cfg["out"] and p.get("m", cfg["mac"]) == cfg["mac"]


def rule_cmds(job, cfg, theta):
    """끄는 규칙을 먼저 넣는다. 켜는 규칙은 5분 기다렸다 켜서(d), 쉬는 시간을 보드도 지킨다."""
    lim, up = job.LIMITS, 1 if job.SIGN > 0 else 0
    base = {"c": "bs", "o": "insert", "m": cfg["mac"], "ts": job.FIELD}
    return [
        {**base, "tr": up, "tv": theta[1], "d": 0, "du": 0, "ps": [{"m": cfg["mac"], "n": cfg["out"], "v": 0}]},
        {**base, "tr": 1 - up, "tv": theta[0], "d": lim["rest"] * 60, "du": lim["max_on"] * 60,
         "ps": [{"m": cfg["mac"], "n": cfg["out"], "v": 1}]},
    ]


def rules_match(job, cfg, theta, rules):
    def key(r):
        p = r["ps"][0]
        return (int(r["tr"]), round(float(r["tv"]), 1), int(r.get("d", 0)), int(r.get("du", 0)), int(p["v"]))
    return sorted(map(key, rules)) == sorted(map(key, rule_cmds(job, cfg, theta)))


def apply(job, cfg, theta, link):
    """이 출력의 규칙만 바꾼다. 다른 규칙은 그대로 둔다. 넣은 뒤 목록으로 확인한다."""
    def listed():
        seen = {}
        for r in link.ask({"c": "bs", "o": "list", "m": cfg["mac"], "ts": job.FIELD},
                          lambda d: d.get("c") == "bs" and d.get("o") == "list"):
            seen[r["sI"]] = r
        return [r for r in seen.values() if is_mine(job, cfg, r)]

    mine = listed()
    for _ in range(3):
        if rules_match(job, cfg, theta, mine):
            return True
        for r in sorted(mine, key=lambda r: -r["sI"]):    # 번호가 밀릴 수 있어 뒤에서부터 지운다
            link.send({"c": "bs", "o": "delete", "m": cfg["mac"], "ts": job.FIELD, "sI": r["sI"]})
            link.pause(0.3)
        for c in rule_cmds(job, cfg, theta):
            link.send(c)
            link.pause(0.3)
        mine = listed()
    if rules_match(job, cfg, theta, mine):
        return True
    link.send({"c": "so", "m": cfg["mac"], "n": cfg["out"], "v": 0})   # 규칙이 불확실하면 끈다
    return False


# ------------------------------------------------------------------ 6. 제어 하나 돌리기
def run_job(cfg, store, link, now, apply_time, dry=False):
    job = check_config(cfg, store.configs())
    state = store.state(cfg["_id"])
    end = now - now % 60
    start = end - 86400
    rows = store.records(cfg["mac"], job.FIELD, cfg["out"], start - 300, end + 60)
    value, on = to_minutes(rows, start, end)
    have = float(np.isfinite(on).sum()) / 60
    doc = {"job": cfg["_id"], "ts": now, "hours": round(have, 1), "applied": False}
    if have < LEARN_HOURS:
        return {**doc, "reason": f"기록이 {have:.1f}시간뿐입니다 ({LEARN_HOURS}시간부터 배움)"}
    if np.nansum(on) < 10:
        return {**doc, "reason": "장치가 거의 켜지지 않아 배울 수 없습니다"}
    cond = store.condition(cfg, start, end)
    got = fit(job, cfg, value, on, cond)
    w = got["w"]
    err = hour_error(job, w, got["lag"], value, on, cond)
    doc.update(w=[float(x) for x in w], lag=got["lag"], epochs=got["epochs"],
               losses=[float(f"{x:.4g}") for x in got["losses"][:200]], err=err and round(err, 3),
               metrics=metrics(cfg, value, on))
    old = state.get("w")
    if old and max(abs(w[i] / old[i] - 1) for i in range(len(w))) > 0.3:
        doc["notice"] = "방이나 장치의 성질이 크게 바뀌었습니다 (창문, 단열, 장치 확인)"
    bad = job.check(w, cfg)
    past = [e for e in store.errors(cfg["_id"]) if e]
    if not bad and (err is None or err > job.CHECK_ERR):
        bad = "예측이 실제와 많이 다릅니다"
    if not bad and len(past) >= 3 and err > max(0.15, 2 * float(np.median(past))):
        bad = "예측 오차가 평소의 2배를 넘었습니다"
    if bad:
        return {**doc, "reason": bad}
    use = np.array(w) if not (apply_time and old) else KEEP_OLD * np.array(old) + (1 - KEEP_OLD) * w
    ahead = store.condition(cfg, end, end + 86400, past=cond)     # 내일 예보. 없으면 어제 값
    theta, sim = best_choice(job, cfg, use, got["lag"], ahead)
    last = state.get("theta")
    theta = safe_choice(job, cfg, theta, last)
    doc.update(theta=list(theta), sim=sim)
    doc["notice"] = doc.get("notice") or job.notice(use, cfg, ahead)
    if not apply_time:
        return {**doc, "reason": "배우기만 했습니다"}
    if dry:
        return {**doc, "reason": "계산만 했습니다 (--dry)"}
    if not cfg.get("auto", True):
        return {**doc, "reason": "자동 적용이 꺼져 있습니다"}
    if have < APPLY_HOURS:
        return {**doc, "reason": f"기록이 {have:.1f}시간입니다 ({APPLY_HOURS}시간부터 적용)"}
    if not rows or now - rows[-1][0] > FRESH_SEC:
        return {**doc, "reason": "보드가 꺼져 있습니다. 어제 규칙을 그대로 씁니다"}
    if not apply(job, cfg, theta, link):
        return {**doc, "reason": "보드에 넣은 규칙을 확인하지 못해 출력을 껐습니다"}
    store.set_state(cfg["_id"], w=[float(x) for x in use], theta=list(theta), lag=got["lag"])
    return {**doc, "applied": True, "w_used": [float(x) for x in use],
            "reason": f"ON {theta[0]} / OFF {theta[1]}{job.UNIT} 적용"}


def metrics(cfg, value, on):
    v = value[np.isfinite(value)]
    o = on[np.isfinite(on)]
    d = v - cfg["target"]
    return {"on_min": round(float(o.sum())), "rmse": round(float(np.sqrt((d ** 2).mean())), 3),
            "mean": round(float(v.mean()), 2), "in_range": round(float((np.abs(d) <= cfg["tol"]).mean()), 3),
            "switches": int(((o[1:] > 0.5) & (o[:-1] <= 0.5)).sum()),
            **({"kwh": round(float(o.sum()) / 60 * cfg["watt"] / 1000, 2)} if cfg.get("watt") else {})}


def run_all(store, link, now, apply_time, dry=False):
    """제어를 하나씩. 하나가 실패해도 다음으로 간다."""
    out = []
    for cfg in store.configs():
        try:
            doc = run_job(cfg, store, link, now, apply_time, dry)
        except Exception as e:
            doc = {"job": cfg.get("_id"), "ts": now, "applied": False, "reason": f"오류: {e}"}
        if not dry:
            store.save(doc)
        log(doc["job"], "|", doc["reason"], *(["|", doc["notice"]] if doc.get("notice") else []))
        out.append(doc)
    return out


def start_job(cfg, store, link, now):
    """배우기 전 하루 동안 쓸 규칙을 넣는다."""
    job = check_config(cfg, store.configs())
    rows = store.records(cfg["mac"], job.FIELD, cfg["out"], now - FRESH_SEC, now + 60)
    if not rows:
        raise ValueError("보드가 꺼져 있습니다")
    theta = safe_choice(job, cfg, job.first_choice(cfg))
    if not apply(job, cfg, theta, link):
        raise ValueError("보드에 넣은 규칙을 확인하지 못해 출력을 껐습니다")
    store.set_state(cfg["_id"], theta=list(theta), w=None, started=now)     # started 가 바뀌면 멈춤(알림)도 풀림
    return theta


# ------------------------------------------------------------------ 7. 늘 지켜보기 (watch)
class Guard:
    """제어 하나를 지켜본다. 보드의 규칙만으로 부족한 것을 서버가 채운다.
      - 30분 제한에 걸려 꺼졌으면 5분 쉬고 다시 켠다
      - 예전 펌웨어는 켜는 규칙이 다시 실행되면 30분 타이머가 늘어나므로, 30분을 넘으면 서버가 끈다
      - 제한에 3번 이어서 걸리는 동안 켜는 값에도 못 미치고 나아지지 않으면 끄고 알린다 (사람이 start 로 다시 시작)
    """
    GRACE = 30      # 기록이 늦게 오는 것을 봐 주는 시간 (초)

    def __init__(self, job, cfg, now):
        self.job, self.cfg = job, cfg
        self.on = self.value = self.seen = None
        self.since = now
        self.limited = self.alarm = False
        self.hits = 0
        self.best = None                 # 지난번 제한에 걸렸을 때의 값
        self.sent = -1e9

    def _so(self, v, now):
        if now - self.sent < 20:         # 같은 명령을 쏟아내지 않는다
            return []
        self.sent = now
        c = {"c": "so", "m": self.cfg["mac"], "n": self.cfg["out"], "v": v}
        return [{**c, "d": self.job.LIMITS["max_on"] * 60}] if v else [c]

    def update(self, now, value, on, theta):
        """보드 상태가 올 때마다. 알림 글이 있으면 돌려준다."""
        s, lim = self.job.SIGN, self.job.LIMITS
        reached = s * value >= s * theta[1]
        note = None
        if self.on is None:
            self.on, self.since = on, now
        elif on != self.on:
            if self.on and not reached and now - self.since >= lim["max_on"] * 60 - self.GRACE:
                self.limited = True
                # 추운 날 천천히 오르거나, 켜는 값 위에서 버티는 것은 정상이라 세지 않는다
                better = self.best is None or s * (value - self.best) >= 0.1 or s * value > s * theta[0]
                self.hits = 1 if better else self.hits + 1
                self.best = value
                if self.hits >= 3 and not self.alarm:
                    self.alarm = True
                    note = f"{lim['max_on']}분 제한에 3번 이어서 걸렸는데 나아지지 않아 멈췄습니다 (창문, 장치, 센서 확인)"
            elif self.on:
                self.limited = False     # 목표에 닿았거나 사람이 끔
            self.on, self.since = on, now
        if reached:
            self.limited, self.hits, self.best, self.alarm = False, 0, None, False
        self.value, self.seen = value, now
        return note

    def tick(self, now, theta):
        """몇 초마다. 보낼 명령 목록을 돌려준다."""
        if self.on is None or now - self.seen > FRESH_SEC:
            return []
        s, lim, run = self.job.SIGN, self.job.LIMITS, now - self.since
        if self.on:
            return self._so(0, now) if self.alarm or run >= lim["max_on"] * 60 + self.GRACE else []
        if self.alarm or s * self.value >= s * theta[1]:
            return []
        rest = lim["rest"] * 60
        need = s * self.value <= s * theta[0]
        if self.limited and run >= rest and not (need and run < 2 * rest):
            self.limited = False
            return self._so(1, now)
        if need and run >= 2 * rest + 90:        # 켜는 규칙을 놓쳤을 때 (넣을 때 이미 아래였던 경우)
            return self._so(1, now)
        return []


# ------------------------------------------------------------------ 서버 연결 (MongoDB, MQTT, 날씨)
class MongoStore:
    def __init__(self):
        from pymongo import MongoClient
        self.db = MongoClient("mongodb://127.0.0.1:27017", serverSelectionTimeoutMS=5000, tz_aware=True)["i2r"]

    def configs(self):
        return list(self.db.ai_config.find().sort("_id", 1))

    def add(self, cfg):
        self.db.ai_config.replace_one({"_id": cfg["_id"]}, cfg, upsert=True)

    def state(self, job_id):
        return self.db.ai_state.find_one({"_id": job_id}) or {}

    def set_state(self, job_id, **kw):
        self.db.ai_state.update_one({"_id": job_id}, {"$set": {**kw, "ts": time.time()}}, upsert=True)

    def records(self, mac, field, out, start, end):
        from datetime import datetime, timezone
        t = [datetime.fromtimestamp(x, timezone.utc) for x in (start, end)]
        cur = self.db.records.find({"mac": mac, "ts": {"$gte": t[0], "$lt": t[1]}},
                                   {"_id": 0, "ts": 1, "out": 1, field: 1}).sort("ts", 1)
        return [(r["ts"].timestamp(), r[field], 1 if r["out"][out] else 0) for r in cur
                if isinstance(r.get(field), (int, float)) and isinstance(r.get("out"), list) and len(r["out"]) > out]

    def save(self, doc):
        self.db.ai_days.insert_one(dict(doc))

    def errors(self, job_id, n=14):
        return [d["err"] for d in self.db.ai_days.find({"job": job_id, "err": {"$gt": 0}}).sort("ts", -1).limit(n)]

    def last(self, job_id):
        return self.db.ai_days.find_one({"job": job_id}, {"_id": 0, "losses": 0}, sort=[("ts", -1)])

    def condition(self, cfg, start, end, past=None):
        """1분마다의 바깥 온도. 앞날(past 를 줌)은 예보, 못 받으면 어제 값."""
        col = self.db.weather
        key = f"{cfg['lat']:.2f},{cfg['lon']:.2f}"
        doc = col.find_one({"_id": key})
        if not doc or time.time() - doc["got"] > 1800:
            try:
                t, v = fetch_weather(cfg["lat"], cfg["lon"])
                doc = {"_id": key, "got": time.time(), "t": t, "v": v}
                col.replace_one({"_id": key}, doc, upsert=True)
            except Exception as e:
                log("날씨를 받지 못했습니다:", type(e).__name__)
        mid = np.arange(start, end, 60) + 30
        if doc and doc["t"][0] <= start and doc["t"][-1] >= end:
            return np.interp(mid, doc["t"], doc["v"])
        if past is not None:
            return past
        raise ValueError("바깥 온도 기록이 없습니다")


def parse_weather(j):
    p = [(t, v) for t, v in zip(j["hourly"]["time"], j["hourly"]["temperature_2m"]) if v is not None]
    return [float(x[0]) for x in p], [float(x[1]) for x in p]


def fetch_weather(lat, lon):
    """Open-Meteo (키 없음, 비상업 무료). 위치는 소수 둘째 자리까지만 보낸다 (약 1km)."""
    url = (f"https://api.open-meteo.com/v1/forecast?latitude={lat:.2f}&longitude={lon:.2f}"
           "&hourly=temperature_2m&past_days=2&forecast_days=3&timeformat=unixtime")
    with urllib.request.urlopen(url, timeout=20) as r:
        return parse_weather(json.load(r))


class MqttLink:
    """보드와 주고받기 (i2r/{그룹}/in, out)"""

    def __init__(self, host, port, user, password, group, name="i2r-ai"):
        import paho.mqtt.client as mqtt
        self.t_in, self.t_out = f"i2r/{group}/in", f"i2r/{group}/out"
        self.box = queue.Queue()
        name = f"{name}-{os.getpid()}"
        try:
            self.c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=name)
        except AttributeError:
            self.c = mqtt.Client(client_id=name)          # paho 1.x (우분투 24.04)
        if user:
            self.c.username_pw_set(user, password)
        ready = queue.Queue()
        self.c.on_connect = lambda c, *a: c.subscribe(self.t_out)
        self.c.on_subscribe = lambda *a: ready.put(1)
        self.c.on_message = self._got
        self.c.connect(host, port, 60)
        self.c.loop_start()
        ready.get(timeout=20)

    def _got(self, c, u, m):
        try:
            d = json.loads(m.payload.decode("utf-8"))
        except ValueError:
            return
        if isinstance(d, dict):
            self.box.put(d)

    def send(self, cmd):
        self.c.publish(self.t_in, json.dumps(cmd, ensure_ascii=False))

    def pause(self, sec):
        time.sleep(sec)

    def ask(self, cmd, match, first=6.0, quiet=1.5):
        """명령을 보내고 답을 모은다. 첫 답은 6초, 그다음은 1.5초 조용하면 끝."""
        while not self.box.empty():
            self.box.get_nowait()
        self.send(cmd)
        got, until = [], time.time() + first
        while time.time() < until:
            try:
                d = self.box.get(timeout=max(0.01, until - time.time()))
            except queue.Empty:
                break
            if str(d.get("fr") or d.get("m") or "").upper() == cmd["m"] and match(d):
                got.append(d)
                until = time.time() + quiet
        return got

    def close(self):
        self.c.disconnect()
        self.c.loop_stop()


def watch(store, link):
    guards, cfgs, loaded = {}, {}, 0
    log("지켜보기 시작")
    while True:
        now = time.time()
        if now - loaded > 60:
            loaded = now
            states = {c["_id"]: store.state(c["_id"]) for c in store.configs()}
            cfgs = {c["_id"]: (c, states[c["_id"]].get("theta")) for c in store.configs() if c["_id"] in states}
            for i in list(guards):
                if i not in cfgs or guards[i].cfg != cfgs[i][0] or guards[i].started != states[i].get("started"):
                    del guards[i]
            for i, (c, theta) in cfgs.items():
                if theta and i not in guards:
                    guards[i] = Guard(load_job(c["kind"]), c, now)
                    guards[i].started = states[i].get("started")
        try:
            d = link.box.get(timeout=5)
        except queue.Empty:
            d = {}
        now = time.time()
        mac = str(d.get("fr") or d.get("m") or "").upper()
        for i, g in guards.items():
            theta = cfgs[i][1]
            v, o = d.get(g.job.FIELD), d.get("out")
            if (mac == g.cfg["mac"] and "c" not in d and isinstance(v, (int, float))
                    and isinstance(o, list) and len(o) > g.cfg["out"]):
                note = g.update(now, v, 1 if o[g.cfg["out"]] else 0, theta)
                if note:
                    log(i, note)
                    store.save({"job": i, "ts": now, "applied": False, "alarm": True, "reason": note})
            for c in g.tick(now, theta):
                log(i, "다시 켜기" if c["v"] else "끄기")
                link.send(c)


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd not in ("add", "start", "learn", "run", "watch", "status"):
        sys.exit(__doc__)
    store = MongoStore()
    if cmd == "status":
        for c in store.configs():
            print(c["_id"], json.dumps(store.last(c["_id"]) or "아직 기록 없음", ensure_ascii=False))
        return
    if cmd == "add":
        with open(sys.argv[2], encoding="utf-8") as f:
            cfg = json.load(f)
        check_config(cfg, store.configs())
        store.add(cfg)
        return print("더했습니다:", cfg["_id"])
    env = {}
    with open(os.environ.get("I2R_ENV", "/etc/i2r/server.env"), encoding="utf-8") as f:
        for line in f:
            if "=" in line and not line.startswith("#"):
                k, v = line.strip().split("=", 1)
                env[k.strip()] = v.strip().strip('"')
    lock = None
    if cmd != "watch":                   # 학습은 한 번에 하나만
        lock = socket.socket()
        try:
            lock.bind(("127.0.0.1", LOCK_PORT))
        except OSError:
            sys.exit("이미 돌고 있습니다")
    link = MqttLink("127.0.0.1", int(env.get("MQTT_PORT", "1883")), env["MQTT_USER"], env["MQTT_PASS"], env["GROUP"])
    try:
        if cmd == "watch":
            watch(store, link)
        elif cmd == "start":
            cfg = next((c for c in store.configs() if c["_id"] == sys.argv[2]), None) or sys.exit("그런 제어가 없습니다")
            print("처음 규칙:", start_job(cfg, store, link, time.time()))
        else:
            run_all(store, link, time.time(), cmd == "run", "--dry" in sys.argv)
    finally:
        link.close()


if __name__ == "__main__":
    main()

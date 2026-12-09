// interpreter.js - Otto 명령 해석기 (화면, 서버와 상관없는 순수 JavaScript)
//
//   check(cmd, table)          명령 JSON을 펌웨어 규칙으로 검사한다 → { ok, errors, warnings, infos, norm }
//   plan(norm, table, start)   검사한 명령을 시간별 모터 값(구간 목록)으로 바꾼다 → { segments, durationMs, ... }
//   sampleAt(p, ms)            plan 결과에서 ms 시점의 모터 값 → { yl, yr, fl, fr }
//   evalValue(v, cal)          동작 표의 값("90-tR", "vR|400" 같은 식)을 숫자로
//   clipSimplify(keys, tol)    녹화한 키프레임을 로봇에 넣을 만큼 줄인다 (내 동작 om)
//   clipSample(keys, ms)       키프레임 재생: 펌웨어 clip.h 의 clipRun 과 같은 계산
//   clipMessages(n, tx, keys)  om save 메시지들 (한 메시지 512바이트 안)
//
// 규칙의 근거: i2r-server protocol.md 10장, standalone/i2r-otto/motion.h (Otto::command, prepare, stop, loop),
// OttoI2R 1.1.0 (walkFront 등). 동작 순서와 시간은 motions.json(동작 표)에 있다.
// sim/web/otto.html 이 쓰고, 나중에 i2r.link(React)도 이 파일을 그대로 가져다 쓴다.
//
// 모터 값: yl, yr = 엉덩이 각도(0~180, 90 = 가운데), fl, fr = 발 속도(+ 앞으로, - 뒤로, us 단위, 0 = 멈춤)

const KNOWN_FIELDS = new Set(["c", "a", "du", "sp", "m", "id"]);
const POSE_FIELDS = new Set(["c", "a", "m", "id", "yl", "yr", "fl", "fr"]);
const SPEED_ACTIONS = new Set(["wf", "wb", "rf", "rb"]); // 펌웨어에서 sp가 적용되는 동작 (runV가 있는 것)
// 모터 한계: OttoI2R 1.1.0 이 막는 기구 범위 (writeYL, writeYR, ottoRollFeet). 펌웨어 clip.h 와 같다
export const POSE_LIMITS = { yl: [55, 180], yr: [0, 135], fl: [-400, 400], fr: [-400, 400] };
export const CLIP = { slots: 8, maxKeys: 200, maxMs: 60000, msgMax: 512 };
const POSE_FEET_MS = 500;  // 이 시간 동안 새 pose 가 없으면 로봇이 발을 멈춘다
const NOT_IN_FIRMWARE = new Set(["hip", "feet"]);
const ENDLESS_PREVIEW_MS = 10000; // du = 0(계속)일 때 미리보기로 보여 줄 길이

// ---- 동작 표의 값 ----
export function evalValue(v, cal) {
  if (typeof v === "number") return v;
  if (typeof v !== "string") throw new Error("값이 올바르지 않습니다: " + JSON.stringify(v));
  let [expr, cap] = v.replace(/\s/g, "").split("|");
  const tokens = expr.match(/[+-]|[A-Za-z]+|\d+(\.\d+)?/g) || [];
  let total = 0, sign = 1;
  for (const t of tokens) {
    if (t === "+") continue;
    if (t === "-") { sign = -sign; continue; }
    const n = /^[A-Za-z]/.test(t) ? cal[t] : Number(t);
    if (typeof n !== "number" || Number.isNaN(n)) throw new Error("동작 표에 없는 이름: " + t);
    total += sign * n;
    sign = 1;
  }
  if (cap !== undefined) {
    const c = Number(cap);
    total = Math.max(-c, Math.min(c, total));
  }
  return total;
}

// ---- 검사 ----
export function check(cmd, table) {
  const errors = [], warnings = [], infos = [];
  const done = (norm) => ({ ok: errors.length === 0, errors, warnings, infos, norm: errors.length ? null : norm });
  const L = table.limits;

  if (typeof cmd === "string") {
    try { cmd = JSON.parse(cmd); } catch (e) { errors.push("JSON 모양이 아닙니다: " + e.message); return done(null); }
  }
  if (!cmd || typeof cmd !== "object" || Array.isArray(cmd)) { errors.push("{ } 로 묶인 명령 하나를 넣으세요."); return done(null); }
  if (cmd.c !== "ot") {
    errors.push(`미리보기는 ot(동작) 명령만 합니다. 받은 c: ${JSON.stringify(cmd.c)}`);
    return done(null);
  }
  const a = cmd.a;
  for (const k of Object.keys(cmd)) {
    if (!(a === "pose" ? POSE_FIELDS : KNOWN_FIELDS).has(k)) warnings.push(`${k}: 이 명령에서 로봇이 쓰지 않는 필드입니다.`);
  }
  if (a === "pose") return checkPose(cmd, errors, warnings, infos, done);
  if (typeof a !== "string" || !a) { errors.push("a(동작 코드)가 없습니다. 예: \"wf\""); return done(null); }
  if (a === "stop") {
    infos.push("지금 하는 동작을 멈춥니다. 발은 멈추고, 춤·데모였으면 엉덩이를 가운데로 돌립니다.");
    return done({ a, du: 0, sp: L.sp_default, endless: false });
  }
  if (NOT_IN_FIRMWARE.has(a)) {
    errors.push(`"${a}"는 지금 펌웨어에 없는 동작입니다. 로봇은 bad_action으로 답합니다. ` +
      "모터를 하나씩 움직이는 것은 [직접 움직이기]에서 시뮬레이터 안에서만 됩니다.");
    return done(null);
  }
  const act = table.actions[a];
  if (!act) { errors.push(`모르는 동작 "${a}"입니다. 로봇은 bad_action으로 답합니다.`); return done(null); }

  let du = cmd.du, sp = cmd.sp;
  // 펌웨어는 doc["du"] | 2 처럼 읽어서, 숫자가 아니면 오류 없이 기본값을 쓴다
  if (du === undefined) { du = L.du_default; infos.push(`du가 없어서 기본 ${L.du_default}초 동안 합니다.`); }
  else if (typeof du !== "number" || !Number.isFinite(du)) {
    warnings.push(`du ${JSON.stringify(du)}는 숫자가 아니어서 로봇은 기본 ${L.du_default}초를 씁니다.`); du = L.du_default;
  }
  if (sp === undefined) { sp = L.sp_default; }
  else if (typeof sp !== "number" || !Number.isFinite(sp)) {
    warnings.push(`sp ${JSON.stringify(sp)}는 숫자가 아니어서 로봇은 기본 ${L.sp_default}%를 씁니다.`); sp = L.sp_default;
  }

  if (!Number.isInteger(du)) { warnings.push(`du ${du} → 로봇은 소수점을 버리고 ${Math.trunc(du)}초를 씁니다.`); du = Math.trunc(du); }
  if (!Number.isInteger(sp)) { warnings.push(`sp ${sp} → 로봇은 소수점을 버리고 ${Math.trunc(sp)}%를 씁니다.`); sp = Math.trunc(sp); }
  let endless = false;
  if (du <= 0) {
    endless = true;
    warnings.push(`du ${du} → stop 명령이 올 때까지 계속합니다. 미리보기는 ${ENDLESS_PREVIEW_MS / 1000}초만 보여 줍니다.`);
  } else if (du > L.du_max) {
    warnings.push(`du ${du} → 로봇은 최대 ${L.du_max}초로 줄입니다.`); du = L.du_max;
  }
  if (sp < L.sp_min || sp > L.sp_max) {
    const c = Math.max(L.sp_min, Math.min(L.sp_max, sp));
    warnings.push(`sp ${sp} → 로봇은 ${c}%를 씁니다 (${L.sp_min}~${L.sp_max}).`); sp = c;
  }
  if (!SPEED_ACTIONS.has(a) && cmd.sp !== undefined && sp !== L.sp_default) {
    warnings.push(`sp: "${act.name}"에는 속도가 적용되지 않습니다 (wf, wb, rf, rb만).`);
  }
  if (act.note) infos.push(act.note);
  return done({ a, du, sp, endless });
}

// pose: {"c":"ot","a":"pose","yl","yr","fl","fr"} (standalone 0.1.12 부터)
const POSE_NAMES = { yl: "왼쪽 엉덩이 yl", yr: "오른쪽 엉덩이 yr", fl: "왼발 fl", fr: "오른발 fr" };
function checkPose(cmd, errors, warnings, infos, done) {
  const pose = { yl: 90, yr: 90, fl: 0, fr: 0 };
  let any = false;
  for (const [k, [lo, hi]] of Object.entries(POSE_LIMITS)) {
    if (cmd[k] === undefined) continue;
    any = true;
    const v = cmd[k];
    if (typeof v !== "number" || !Number.isFinite(v)) {
      errors.push(`${POSE_NAMES[k]} ${JSON.stringify(v)}는 숫자가 아닙니다. 로봇은 bad_v로 답하고 움직이지 않습니다.`);
      continue;
    }
    const c = Math.max(lo, Math.min(hi, Math.round(v)));
    if (c !== v) warnings.push(`${POSE_NAMES[k]} ${v} → 로봇은 ${c} 값을 씁니다 (${lo}~${hi}).`);
    pose[k] = c;
  }
  if (!any) warnings.push("값이 하나도 없습니다. 처음 보내면 엉덩이 90 / 90, 발 멈춤이 됩니다.");
  infos.push("pose는 바로 그 자세가 됩니다. 0.5초 동안 다음 pose가 없으면 발이 멈추고, 엉덩이는 그 자리에 있습니다. (standalone 0.1.12부터)");
  return done({ a: "pose", du: 0, sp: 100, endless: false, pose });
}

// ---- 시간별 모터 값 ----
function cycleOf(table, act) {
  if (act.from) {
    const base = table.actions[act.from].cycle;
    return base.slice(act.range[0], act.range[1]);
  }
  return act.cycle || [];
}

// 걷기 속도(sp): OttoI2R walkFront(velocity)와 같은 계산 (정수 나눗셈)
function walkScale(step, v) {
  const s = { ...step };
  const ms = step.ms;
  if (v <= 100) {
    s.ms = Math.trunc(ms * 100 / v);
    s.scaleFeet = v / 100;
  } else {
    const min = { tilt: 150, hold: 50, wait: 10 }[step.k];
    if (min !== undefined) s.ms = Math.max(min, Math.trunc(ms * 100 / v));
    s.scaleFeet = 1;
  }
  return s;
}

export function plan(norm, table, start = {}) {
  const cal = table.cal;
  const L = table.limits;
  const cur = { yl: start.yl ?? 90, yr: start.yr ?? 90, fl: 0, fr: 0, spread: !!start.spread };
  const segments = [];
  let t = 0;
  const notes = [];

  const push = (ms, set, opt = {}) => {
    const from = { yl: cur.yl, yr: cur.yr };
    if (set.yl !== undefined) cur.yl = Math.max(0, Math.min(180, set.yl));
    if (set.yr !== undefined) cur.yr = Math.max(0, Math.min(180, set.yr));
    if (set.fl !== undefined) cur.fl = set.fl;
    if (set.fr !== undefined) cur.fr = set.fr;
    segments.push({ t, ms, from, to: { yl: cur.yl, yr: cur.yr }, fl: cur.fl, fr: cur.fr,
                    ramp: !!opt.ramp, label: opt.label || "" });
    t += ms;
  };
  const stepValues = (step, feetScale = 1) => {
    const o = {};
    for (const k of ["yl", "yr"]) if (step[k] !== undefined) o[k] = evalValue(step[k], cal);
    for (const k of ["fl", "fr"]) if (step[k] !== undefined) o[k] = Math.trunc(evalValue(step[k], cal) * feetScale);
    return o;
  };

  // 펌웨어 Otto::prepare 와 같은 자세 준비
  const prepare = (a, mode) => {
    if ((mode === "walk" || mode === "dance" || mode === "demo") && cur.spread) {
      push(400, { yl: 90, yr: 90 }, { label: "굴리기 자세 → 가운데" });
      cur.spread = false;
    } else if (mode === "slide") {
      if (cur.spread && a === "sr") push(0, { yl: 90, yr: 90 }, { label: "가운데" });
      cur.spread = false;
    } else if ((mode === "roll" || mode === "patrol") && !cur.spread) {
      push(1000, { yr: 0, yl: 180 }, { label: "굴리기 자세 (엉덩이 0 / 180)" });
      cur.spread = true;
    }
  };

  // 한 동작을 durMs 동안 (prepare 다음부터 잰다). 펌웨어 Otto::loop 와 같은 방식
  const runAction = (a, durMs, sp) => {
    const act = table.actions[a];
    prepare(a, act.mode);
    const t0 = t;
    if (act.mode === "walk" || act.mode === "slide") {
      // 한 걸음(cycle)은 중간에 끊기지 않는다. 시간이 남아 있으면 다음 걸음을 시작한다
      const cyc = cycleOf(table, act);
      let n = 0;
      while (t - t0 < durMs && n < 500) {
        for (const st of cyc) {
          const s = act.speed === "walk" ? walkScale(st, sp) : { ...st, scaleFeet: 1 };
          push(s.ms, stepValues(s, s.scaleFeet), { ramp: s.ramp, label: `${act.name} ${n + 1}걸음` });
        }
        n++;
      }
      if (act.mode === "slide") push(0, { fl: 0, fr: 0 }, { label: "멈춤" });
    } else if (act.mode === "roll" || act.mode === "patrol") {
      let v = stepValues(act.hold);
      if (act.speed === "roll") {
        let fl = Math.trunc(cal.vL * sp / 100) * Math.sign(v.fl), fr = Math.trunc(cal.vR * sp / 100) * Math.sign(v.fr);
        const fastest = Math.max(Math.abs(fl), Math.abs(fr));
        if (fastest > L.roll_max) {
          fl = Math.trunc(fl * L.roll_max / fastest); fr = Math.trunc(fr * L.roll_max / fastest);
        }
        v = { fl, fr };
      }
      push(durMs, v, { label: act.name });
      push(0, { fl: 0, fr: 0 }, { label: "멈춤" });
    } else if (act.mode === "dance") {
      // 단계마다 시간이 지나면 다음 단계. 시간이 끝나면 단계 중간이라도 멈춘다
      const cyc = cycleOf(table, act);
      let i = 0;
      while (t - t0 < durMs) {
        const st = cyc[i % cyc.length];
        push(Math.min(st.ms, durMs - (t - t0)), stepValues(st), { label: act.name });
        i++;
      }
      push(0, { fl: 0, fr: 0, yl: 90, yr: 90 }, { label: "멈춤 (엉덩이 가운데)" });
    } else if (act.mode === "demo") {
      for (const [sub, sec] of act.sequence) {
        if (t - t0 >= durMs) break;
        const left = durMs - (t - t0);
        runAction(sub, Math.min(sec * 1000, left), table.limits.sp_default);
      }
      push(0, { fl: 0, fr: 0, yl: 90, yr: 90 }, { label: "멈춤 (엉덩이 가운데)" });
      cur.spread = false;
    }
  };

  if (norm.a === "stop") {
    push(300, { fl: 0, fr: 0 }, { label: "멈춤" });
  } else if (norm.a === "pose") {
    const p = norm.pose;
    push(POSE_FEET_MS, p, { label: "pose" });
    push(300, { fl: 0, fr: 0 }, { label: "0.5초 동안 새 pose가 없어 발 멈춤" });
    cur.spread = p.yl >= 160 && p.yr <= 20;
  } else {
    const act = table.actions[norm.a];
    const durMs = norm.endless ? ENDLESS_PREVIEW_MS : norm.du * 1000;
    runAction(norm.a, durMs, norm.sp);
    if (act.mode === "walk" || act.mode === "slide") {
      const over = t - durMs;
      if (over > 50) notes.push(`걸음은 중간에 끊기지 않아서, 마지막 걸음까지 약 ${(t / 1000).toFixed(1)}초 걸립니다.`);
    }
  }
  return { segments, durationMs: t, endless: !!norm.endless, end: { yl: cur.yl, yr: cur.yr, spread: cur.spread }, notes };
}

export function sampleAt(p, ms) {
  const segs = p.segments;
  if (!segs.length) return { yl: 90, yr: 90, fl: 0, fr: 0 };
  let s = segs[0];
  for (const x of segs) { if (x.t <= ms) s = x; else break; }
  let yl = s.to.yl, yr = s.to.yr;
  if (s.ramp && s.ms > 0 && ms < s.t + s.ms) {
    const k = Math.max(0, (ms - s.t) / s.ms);
    yl = s.from.yl + (s.to.yl - s.from.yl) * k;
    yr = s.from.yr + (s.to.yr - s.from.yr) * k;
  }
  return { yl, yr, fl: s.fl, fr: s.fr, label: s.label };
}

// ---- 내 동작 (om) ----
// 키프레임: { t(ms), yl, yr, fl, fr }. 로봇에는 [ms, yl, yr, fl, fr] 로 보낸다.

// 엉덩이는 키프레임 사이를 직선으로, 발은 그 키프레임의 속도를 유지 (펌웨어 clip.h clipRun 과 같다)
export function clipSample(keys, ms) {
  if (!keys.length) return { yl: 90, yr: 90, fl: 0, fr: 0 };
  let i = 0;
  while (i + 1 < keys.length && keys[i + 1].t <= ms) i++;
  const a = keys[i], b = keys[i + 1];
  let yl = a.yl, yr = a.yr;
  if (b && b.t > a.t) {
    const f = Math.max(0, (ms - a.t) / (b.t - a.t));
    yl = Math.round(a.yl + (b.yl - a.yl) * f);
    yr = Math.round(a.yr + (b.yr - a.yr) * f);
  }
  return { yl, yr, fl: a.fl, fr: a.fr };
}

// 녹화(슬라이더를 움직일 때마다 한 개)를 줄인다. 범위를 맞추고, 직선으로 이어도 tol도 안에 드는 엉덩이 점은 뺀다.
// 발 속도가 바뀌는 점과 처음, 끝은 남긴다. 그래도 많으면 tol을 늘린다.
export function clipSimplify(raw, tol = 1.5) {
  if (!raw.length) return [];
  const t0 = raw[0].t;
  const fix = (k) => {
    const o = { t: Math.round(k.t - t0) };
    for (const [n, [lo, hi]] of Object.entries(POSE_LIMITS)) o[n] = Math.max(lo, Math.min(hi, Math.round(k[n])));
    return o;
  };
  let keys = raw.map(fix).filter((k) => k.t <= CLIP.maxMs);
  // 같은 ms 의 점은 마지막 것만
  keys = keys.filter((k, i) => !(keys[i + 1] && keys[i + 1].t === k.t));
  if (keys.length && keys[0].t !== 0) keys[0].t = 0;
  for (let round = 0; round < 8; round++) {
    const keep = new Array(keys.length).fill(false);
    keep[0] = keep[keys.length - 1] = true;
    for (let i = 1; i < keys.length; i++) {
      if (keys[i].fl !== keys[i - 1].fl || keys[i].fr !== keys[i - 1].fr) { keep[i] = true; keep[i - 1] = true; }
    }
    // 엉덩이: 남긴 점 사이를 나눠 가며 가장 먼 점을 남긴다 (Douglas-Peucker)
    const split = (s, e) => {
      let worst = -1, wi = -1;
      for (let i = s + 1; i < e; i++) {
        const f = (keys[i].t - keys[s].t) / Math.max(1, keys[e].t - keys[s].t);
        const d = Math.max(Math.abs(keys[s].yl + (keys[e].yl - keys[s].yl) * f - keys[i].yl),
                           Math.abs(keys[s].yr + (keys[e].yr - keys[s].yr) * f - keys[i].yr));
        if (d > worst) { worst = d; wi = i; }
      }
      if (worst > tol) { keep[wi] = true; split(s, wi); split(wi, e); }
    };
    let s = 0;
    for (let i = 1; i < keys.length; i++) if (keep[i]) { split(s, i); s = i; }
    const out = keys.filter((_, i) => keep[i]);
    if (out.length <= CLIP.maxKeys || round === 7) return out.slice(0, CLIP.maxKeys);
    tol *= 2;
  }
  return keys.slice(0, CLIP.maxKeys);
}

// om save 메시지 목록. 키프레임을 512바이트 안에 들어가는 만큼씩 나눈다.
export function clipMessages(n, tx, keys, extra = {}) {
  const msgs = [];
  const size = (o) => new TextEncoder().encode(JSON.stringify(o)).length;
  let cur = { c: "om", a: "save", n, ...extra, tx, p: 0, e: 0, k: [] };
  for (const k of keys) {
    const row = [k.t, k.yl, k.yr, k.fl, k.fr];
    cur.k.push(row);
    if (size(cur) > CLIP.msgMax - 8) {   // e:1 로 바뀌어도 넘지 않게 여유
      cur.k.pop();
      msgs.push(cur);
      cur = { c: "om", a: "save", n, ...extra, p: msgs.length, e: 0, k: [row] };
    }
  }
  cur.e = 1;
  msgs.push(cur);
  return msgs;
}

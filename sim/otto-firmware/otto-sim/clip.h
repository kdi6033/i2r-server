// clip.h - 모터를 하나씩 움직이기(pose)와 내 동작(om: 녹화한 움직임을 저장하고 재생)
//
// (이 파일은 i2r-server/standalone/i2r-otto/clip.h 의 복사본. 그쪽을 고치면 여기도 맞춘다)
// otto-sim.ino 가 motion.h 다음에 #include 한다. Otto 시뮬레이터(i2r-server/sim/web/otto.html)의
// [직접 움직이기]가 이 두 명령을 쓴다. 시뮬레이터의 가상 Otto(sim/otto_board.py)도 같게 답한다.
//
// 1) pose: 엉덩이 각도와 발 속도를 바로 정한다 (슬라이더를 움직이는 동안 따라 움직이기)
//    {"c":"ot","a":"pose","yl":120,"yr":60,"fl":0,"fr":200}
//      yl 왼쪽 엉덩이(45~180), yr 오른쪽 엉덩이(0~145), 90 = 가운데. (범위는 OttoI2R 이 막는 기구 한계)
//      fl 왼발, fr 오른발 속도(-400~400). + 앞으로, - 뒤로, 0 멈춤. 없는 값은 그대로 둔다.
//    - 답은 pose 를 시작할 때 한 번만 보낸다 ({"c":"ot","a":"pose","ok":1}). 틀린 값이면 ok 0, err bad_v.
//    - 안전: 0.5초 동안 새 pose 가 없으면 발을 멈추고, 2초 동안 없으면 pose 를 끝낸다 (엉덩이는 그 자리).
//
// 2) om: 내 동작. 키프레임 [ms, yl, yr, fl, fr] 목록을 칸(n 1~8)에 저장하고 로봇이 스스로 재생한다.
//    {"c":"om","a":"save","n":1,"tx":"인사","p":0,"e":0,"k":[[0,90,90,0,0],[400,120,60,0,0],...]}
//      p 조각 번호(0부터), e 1 = 마지막 조각. 한 메시지는 512바이트까지라 길면 나눠 보낸다.
//      ms 는 처음부터의 시간(0부터, 늘어나기만), 최대 60초, 키프레임 200개까지.
//    {"c":"om","a":"play","n":1,"rp":1}   rp 반복 횟수 (1~100, 0 = stop 까지 계속)
//    {"c":"om","a":"list"}                 저장한 목록: "ls":[{"n":1,"tx":"인사","k":12,"ms":3200}]
//    {"c":"om","a":"del","n":1}
//    멈추기는 {"c":"ot","a":"stop"}. 재생이 끝나면 {"c":"om","a":"end","n":1} 을 보낸다.
//    - 재생: 엉덩이는 키프레임 사이를 직선으로 이어 움직이고, 발은 다음 키프레임까지 그 속도를 유지한다.
//      끝나거나 멈추면 발을 멈추고 엉덩이를 가운데로 세운다.
//    - 저장 자리: SPIFFS /k1.txt ~ /k8.txt (첫 줄 이름, 다음 줄부터 "ms,yl,yr,fl,fr"). 내 음악(/m1.mp3..)과 겹치지 않는다.

#pragma once

const int POSE_YL_MIN = 45, POSE_YL_MAX = 180;   // OttoI2R 1.1.1 의 YL_ANGLE_MIN/MAX
const int POSE_YR_MIN = 0, POSE_YR_MAX = 145;    // OttoI2R 1.1.1 의 YR_ANGLE_MIN/MAX
const int POSE_FEET_MAX = 400;
const unsigned long POSE_FEET_MS = 500;   // 이 시간 동안 pose 가 없으면 발을 멈춘다
const unsigned long POSE_END_MS = 2000;   // 이 시간 동안 pose 가 없으면 pose 를 끝낸다

const int CLIP_SLOTS = 8;
const int CLIP_MAX_KEYS = 200;
const uint32_t CLIP_MAX_MS = 60000;
const int CLIP_MAX_REPEAT = 100;

struct ClipKey {
  uint32_t ms;
  int16_t yl, yr, fl, fr;
};

// ── pose ────────────────────────────────────────────────
unsigned long poseAt = 0;
int poseYL = 90, poseYR = 90, poseFL = 0, poseFR = 0;

void poseRun() {
  unsigned long quiet = millis() - poseAt;
  if (quiet > POSE_END_MS) {
    Serial.println("[pose] 2초 동안 새 값이 없어 끝냅니다");
    otto.stop();
    return;
  }
  if (quiet > POSE_FEET_MS && (poseFL || poseFR)) {
    poseFL = poseFR = 0;
    ottoRollFeet(0, 0);
  }
}
const OttoAction poseAction = {"pose", OTTO_POSE, poseRun, nullptr};

// 숫자 값이면 범위 안으로 맞춰 out 에 넣는다. 값이 없으면 true(그대로), 숫자가 아니면 false.
bool poseField(JsonDocument &doc, const char *key, int lo, int hi, int &out) {
  JsonVariantConst v = doc[key];
  if (v.isNull()) return true;
  if (!v.is<float>()) return false;
  out = constrain((int)lroundf(v.as<float>()), lo, hi);
  return true;
}

void ottoPose(JsonDocument &doc) {
  int yl = poseYL, yr = poseYR, fl = poseFL, fr = poseFR;
  if (otto.current != &poseAction) { yl = 90; yr = 90; fl = 0; fr = 0; }  // 새로 시작하면 빠진 값은 가운데, 멈춤
  if (!poseField(doc, "yl", POSE_YL_MIN, POSE_YL_MAX, yl) || !poseField(doc, "yr", POSE_YR_MIN, POSE_YR_MAX, yr) ||
      !poseField(doc, "fl", -POSE_FEET_MAX, POSE_FEET_MAX, fl) || !poseField(doc, "fr", -POSE_FEET_MAX, POSE_FEET_MAX, fr)) {
    otto.ack("pose", false, "bad_v");
    return;
  }
  bool starting = otto.current != &poseAction;
  if (starting) {
    otto.stop();
    otto.current = &poseAction;
    otto.endless = true;
    otto.hipsSpread = false;   // 다음 동작이 자세를 다시 맞추게 한다 (motion.h 의 prepare)
    hipsFree = true;
    Serial.println("[pose] 시작");
  }
  poseYL = yl; poseYR = yr; poseFL = fl; poseFR = fr;
  moveHip(yr, yl);
  ottoRollFeet(fr, fl);
  poseAt = millis();
  if (starting) otto.ack("pose", true);
}

// ── om: 내 동작 ─────────────────────────────────────────
ClipKey clipRx[CLIP_MAX_KEYS];   // 받는 중인 조각들
int clipRxN = 0, clipRxSlot = 0, clipRxNextPart = -1;
String clipRxTitle;

ClipKey clipKeys[CLIP_MAX_KEYS]; // 재생 중인 동작
int clipN = 0, clipSlot = 0, clipRepeat = 1, clipDone = 0, clipIdx = 0;
unsigned long clipStart = 0;
int clipLastYL = -1, clipLastYR = -1, clipLastFL = 9999, clipLastFR = 9999;

String clipPath(int n) { return "/k" + String(n) + ".txt"; }

void clipReply(const String &a, int n, bool ok, const char *err = nullptr) {
  JsonDocument res;
  res["c"] = "om";
  res["m"] = wifi.mac;
  res["a"] = a;
  if (n) res["n"] = n;
  res["ok"] = ok ? 1 : 0;
  if (err) res["err"] = err;
  String out;
  serializeJson(res, out);
  wifi.publishOut(out);
}

// 이름은 한 줄, 60바이트까지 (UTF-8 글자 중간에서 자르지 않는다)
String clipCleanTitle(String t) {
  t.replace("\r", " ");
  t.replace("\n", " ");
  t.trim();
  if (t.length() > 60) {
    int cut = 60;
    while (cut > 0 && ((uint8_t)t[cut] & 0xC0) == 0x80) cut--;
    t = t.substring(0, cut);
  }
  return t;
}

bool clipLoad(int n, ClipKey *keys, int &count, String &title) {
  File f = SPIFFS.open(clipPath(n), FILE_READ);
  if (!f) return false;
  title = f.readStringUntil('\n');
  count = 0;
  while (f.available() && count < CLIP_MAX_KEYS) {
    String line = f.readStringUntil('\n');
    long v[5];
    if (sscanf(line.c_str(), "%ld,%ld,%ld,%ld,%ld", &v[0], &v[1], &v[2], &v[3], &v[4]) != 5) continue;
    keys[count++] = {(uint32_t)v[0], (int16_t)v[1], (int16_t)v[2], (int16_t)v[3], (int16_t)v[4]};
  }
  f.close();
  return count > 0;
}

void clipFinish() {
  int n = clipSlot;
  otto.stop();   // 발을 멈추고 엉덩이를 가운데로 (motion.h 의 stop)
  clipReply("end", n, true);
}

void clipRun() {
  uint32_t last = clipKeys[clipN - 1].ms;
  uint32_t t = millis() - clipStart;
  if (t >= last) {
    clipDone++;
    if (clipRepeat != 0 && clipDone >= clipRepeat) {
      clipFinish();
      return;
    }
    clipStart += max(last, (uint32_t)20);   // 다음 반복 (키프레임이 하나뿐이어도 빨리 돌지 않게)
    clipIdx = 0;
    t = millis() - clipStart;
  }
  while (clipIdx + 1 < clipN && clipKeys[clipIdx + 1].ms <= t) clipIdx++;
  const ClipKey &a = clipKeys[clipIdx];
  int yl = a.yl, yr = a.yr;
  if (clipIdx + 1 < clipN) {   // 엉덩이: 다음 키프레임까지 직선으로
    const ClipKey &b = clipKeys[clipIdx + 1];
    float f = (float)(t - a.ms) / (float)(b.ms - a.ms);
    yl = lroundf(a.yl + (b.yl - a.yl) * f);
    yr = lroundf(a.yr + (b.yr - a.yr) * f);
  }
  if (yl != clipLastYL || yr != clipLastYR) {
    moveHip(yr, yl);
    clipLastYL = yl;
    clipLastYR = yr;
  }
  if (a.fl != clipLastFL || a.fr != clipLastFR) {   // 발: 이 키프레임의 속도를 유지
    ottoRollFeet(a.fr, a.fl);
    clipLastFL = a.fl;
    clipLastFR = a.fr;
  }
}
const OttoAction clipAction = {"clip", OTTO_CLIP, clipRun, nullptr};

int clipSlotArg(JsonDocument &doc) {
  JsonVariantConst v = doc["n"];
  if (!v.is<int>()) return 0;
  int n = v.as<int>();
  return (n >= 1 && n <= CLIP_SLOTS) ? n : 0;
}

void clipSave(JsonDocument &doc) {
  int n = clipSlotArg(doc);
  int part = doc["p"] | 0;
  bool end = (doc["e"] | 0) != 0;
  if (!n) { clipReply("save", 0, false, "bad_n"); return; }
  if (part == 0) {   // 새로 받기 시작
    clipRxN = 0;
    clipRxSlot = n;
    clipRxTitle = clipCleanTitle(doc["tx"] | "");
    clipRxNextPart = 0;
  }
  if (n != clipRxSlot || part != clipRxNextPart) {   // 조각이 빠졌거나 순서가 틀렸다 → 처음부터 다시
    clipRxNextPart = -1;
    clipReply("save", n, false, "bad_part");
    return;
  }
  JsonArrayConst ks = doc["k"].as<JsonArrayConst>();
  for (JsonArrayConst k : ks) {
    if (k.size() != 5 || clipRxN >= CLIP_MAX_KEYS) {
      clipRxNextPart = -1;
      clipReply("save", n, false, clipRxN >= CLIP_MAX_KEYS ? "too_long" : "bad_v");
      return;
    }
    for (int i = 0; i < 5; i++) {
      if (!k[i].is<float>()) { clipRxNextPart = -1; clipReply("save", n, false, "bad_v"); return; }
    }
    long ms = lroundf(k[0].as<float>());
    uint32_t prev = clipRxN ? clipRx[clipRxN - 1].ms : 0;
    if (ms < 0 || (uint32_t)ms > CLIP_MAX_MS || (clipRxN && (uint32_t)ms < prev) || (!clipRxN && ms != 0)) {
      clipRxNextPart = -1;
      clipReply("save", n, false, "bad_v");   // 시간은 0부터 시작해서 늘어나기만, 60초까지
      return;
    }
    clipRx[clipRxN++] = {(uint32_t)ms,
                         (int16_t)constrain((int)lroundf(k[1].as<float>()), POSE_YL_MIN, POSE_YL_MAX),
                         (int16_t)constrain((int)lroundf(k[2].as<float>()), POSE_YR_MIN, POSE_YR_MAX),
                         (int16_t)constrain((int)lroundf(k[3].as<float>()), -POSE_FEET_MAX, POSE_FEET_MAX),
                         (int16_t)constrain((int)lroundf(k[4].as<float>()), -POSE_FEET_MAX, POSE_FEET_MAX)};
  }
  clipRxNextPart++;
  if (!end) { clipReply("save", n, true); return; }   // 다음 조각을 기다린다
  clipRxNextPart = -1;
  if (clipRxN == 0) { clipReply("save", n, false, "bad_v"); return; }
  if (otto.current == &clipAction && clipSlot == n) otto.stop();   // 재생 중인 칸을 바꾸면 먼저 멈춘다
  File f = SPIFFS.open(clipPath(n), FILE_WRITE);
  if (!f) { clipReply("save", n, false, "fs_fail"); return; }
  f.print(clipRxTitle + "\n");
  for (int i = 0; i < clipRxN; i++) {
    const ClipKey &k = clipRx[i];
    f.printf("%lu,%d,%d,%d,%d\n", (unsigned long)k.ms, k.yl, k.yr, k.fl, k.fr);
  }
  f.close();
  Serial.printf("[내 동작] %d번 저장: %s (%d개, %.1f초)\n", n, clipRxTitle.c_str(), clipRxN, clipRx[clipRxN - 1].ms / 1000.0);
  clipReply("save", n, true);
}

void clipPlay(JsonDocument &doc) {
  int n = clipSlotArg(doc);
  if (!n) { clipReply("play", 0, false, "bad_n"); return; }
  int rp = doc["rp"] | 1;
  rp = constrain(rp, 0, CLIP_MAX_REPEAT);
  String title;
  otto.stop();   // 재생 버퍼를 다시 채우므로 하던 동작을 먼저 멈춘다
  if (!clipLoad(n, clipKeys, clipN, title)) { clipReply("play", n, false, "no_clip"); return; }
  clipSlot = n;
  clipRepeat = rp;
  clipDone = 0;
  clipIdx = 0;
  clipLastYL = clipLastYR = -1;
  clipLastFL = clipLastFR = 9999;
  otto.hipsSpread = false;
  hipsFree = true;
  otto.current = &clipAction;
  otto.endless = true;   // 끝은 clipRun 이 정한다
  clipStart = millis();
  Serial.printf("[내 동작] %d번 재생: %s (%d개, %s)\n", n, title.c_str(), clipN, rp ? (String(rp) + "번").c_str() : "stop 까지");
  clipReply("play", n, true);
}

void clipList() {
  JsonDocument res;
  res["c"] = "om";
  res["m"] = wifi.mac;
  res["a"] = "list";
  res["ok"] = 1;
  JsonArray ls = res["ls"].to<JsonArray>();
  // 칸마다 SPIFFS.exists() 를 부르면 없는 파일을 찾느라 칸마다 0.4초쯤 걸린다. 파일 목록을 한 번만 훑는다
  bool have[CLIP_SLOTS + 1] = {false};
  File root = SPIFFS.open("/");
  for (File f = root.openNextFile(); f; f = root.openNextFile()) {
    String nm = f.name();  // "k1.txt" (보드 패키지에 따라 "/k1.txt")
    f.close();
    if (nm.startsWith("/")) nm = nm.substring(1);
    if (nm.length() == 6 && nm[0] == 'k' && nm.endsWith(".txt")) {
      int n = nm[1] - '0';
      if (n >= 1 && n <= CLIP_SLOTS) have[n] = true;
    }
  }
  root.close();
  static ClipKey tmp[CLIP_MAX_KEYS];
  for (int n = 1; n <= CLIP_SLOTS; n++) {
    int cnt;
    String title;
    if (!have[n] || !clipLoad(n, tmp, cnt, title)) continue;
    JsonObject o = ls.add<JsonObject>();
    o["n"] = n;
    o["tx"] = title;
    o["k"] = cnt;
    o["ms"] = tmp[cnt - 1].ms;
  }
  String out;
  serializeJson(res, out);
  wifi.publishOut(out);
}

void clipCommand(JsonDocument &doc) {
  String a = doc["a"] | "";
  if (a == "save") { clipSave(doc); return; }
  if (a == "play") { clipPlay(doc); return; }
  if (a == "list") { clipList(); return; }
  if (a == "del") {
    int n = clipSlotArg(doc);
    if (!n) { clipReply("del", 0, false, "bad_n"); return; }
    if (otto.current == &clipAction && clipSlot == n) otto.stop();
    SPIFFS.remove(clipPath(n));   // 없는 칸이어도 괜찮다
    clipReply("del", n, true);
    return;
  }
  clipReply(a, 0, false, "bad_action");
}

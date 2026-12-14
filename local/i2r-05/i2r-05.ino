// i2r-05.ino: i2r-05 현장 서버 허브 (i2r-server 그룹 ② local)
//
// 같은 공유기에 있는 i2r-02/03/04 보드 여러 대를 한 홈페이지에서 보고 제어한다.
// 인터넷이나 다른 서버가 필요 없다. i2r-05 한 대가 아래 세 가지를 모두 한다.
//
//   ① MQTT 서버 (포트 1883, PicoMQTT)   보드가 접속해 i2r 프로토콜(protocol.md pv 1)로 주고받는다
//   ② 홈페이지 (포트 80)                 http://i2r-hub.local  (보드마다 standalone과 같은 화면)
//   ③ 보드 관리                          보드 목록, 상태 모으기, 이름 저장, 시간 맞추기, 명령 전달
//
//   휴대폰·PC ──웹(HTTP)──▶ i2r-05 ──MQTT i2r/local/in──▶ i2r-03, i2r-03, i2r-04 ...
//                                   ◀──MQTT i2r/local/out── (상태, 목록, 오류, hello, lw)
//
// [이름으로 찾기] 공유기에서 IP를 정하지 않는다. 허브가 mDNS로 "i2r-hub.local" 이름을 알린다.
//   사람은 http://i2r-hub.local 로 들어오고, 보드도 이 이름으로 MQTT 서버를 찾는다.
//   (안드로이드 일부 브라우저는 .local을 못 찾는다. 그때는 시리얼에 나온 http://192.168.x.x 로 들어간다)
//
// [브라우저와 허브] 브라우저는 MQTT를 쓰지 않는다. 허브와 HTTP로만 주고받는다.
//   GET  /api/state  허브 정보와 모든 보드의 상태 (화면이 1초마다)
//   POST /api/cmd    standalone 화면과 같은 명령 JSON + "m"(보드 MAC). 허브가 보드에 MQTT로 보내고
//                    답(상태, 목록 줄들, err)을 모아 standalone과 같은 모양으로 돌려준다
//                    목록은 {"items":[...]} 하나로, insert/delete 뒤에도 목록을 돌려준다
//
// [허브가 직접 하는 것]
//   기기 등록     새 보드가 접속하면 자동으로 등록하고 저장한다 (NVS "hubboard"). 허브를 껐다 켜도 남는다
//                지운 보드는 목록에서 사라지고, 다시 접속하면(전원을 껐다 켜기 등) 새 보드처럼 자동으로 등록된다
//   이름(⚙)     보드 이름, 입력·출력 이름은 허브에 저장한다 (NVS "hubname", MAC별). 보드는 바꾸지 않는다
//   시간         허브 시계(인터넷 NTP, 없으면 화면의 "동기화")를 모든 보드에 st로 맞춘다.
//                보드가 접속하면 6초 뒤(보드가 접속 직후 5초 동안 명령을 무시하므로), 그리고 1시간마다
//   살아 있음    보드가 접속을 끊으면(MQTT 연결 끊김) 바로, 소식이 150초 없으면 "끊김"
//
// [Wi-Fi 설정] USB(115200)로 {"c":"si","ssid":"..","password":".."} 한 줄. 저장하고 다시 시작한다.
//   i2r-server/sim/setup-board.ps1 -Port COM13 -NoMqtt 가 이 PC의 Wi-Fi로 자동으로 보낸다.
//   개발용: secrets.example.h를 secrets.h로 복사해 적어도 된다 (USB로 저장한 값이 먼저).
// [블루투스] Wi-Fi 정보가 없으면(처음 설치, 또는 SW3 를 짧게 눌러 지운 뒤) "i2r-hub-XXXX" 로 기다린다.
//   i2r.link 펌웨어 화면의 [설정만 다시 보내기 (블루투스)]로 같은 si 를 보낸다 (ble.ino). 기다리는 동안 보드 LED 가
//   파랗게 빠르게 깜박인다. Wi-Fi 에 붙어 있을 때는 블루투스를 켜지 않는다.
// [상태 LED] 켜지면 빨간 불, Wi-Fi 에 연결되고 MQTT 서버가 돌면 1초에 한 번 깜박인다 (PLC, Otto 와 같음).
// [SW3 공장 초기화] 짧게 누르면 Wi-Fi 설정만 지우고(블루투스 대기가 된다), 3초 이상 누르면 등록한 보드와
//   이름까지 지운 뒤 다시 시작한다. 시계는 지우지 않는다.
//
// [보드 설정] ESP32S3 Dev Module, Flash 16MB, PSRAM OPI, Partition 3MB APP/9MB FATFS, 업로드 115200
//   arduino-cli compile --fqbn esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,UploadSpeed=115200 i2r-05
// [필요한 라이브러리] PicoMQTT 1.3.0 이상, ArduinoJson 7, I2R_IoT 0.3.0 이상(I2R_Time만 씀)
//
// [주의]
// - MQTT 서버는 아이디 없이 접속을 받는다. 같은 공유기 안에서만 쓰고, 공유기에서 포트를 밖으로 열지 않는다.
// - 같은 공유기에 붙은 사람은 누구나 홈페이지로 릴레이를 켤 수 있다. 공용 Wi-Fi에서 쓰지 않는다.

#include <WiFi.h>
#include <NetworkServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_mac.h>
#include <ArduinoJson.h>
#include <PicoMQTT.h>
#include <I2R_Time.h>
#include "page.h"
#include "logo.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#endif

const char *VERSION = "local-0.1.4";
const char *HOST_NAME = "i2r-hub";  // http://i2r-hub.local  (보드 펌웨어의 HUB_HOST와 같아야 한다)
const char *GROUP = "local";        // 토픽 i2r/local/in, i2r/local/out (보드 펌웨어의 HUB_GROUP과 같게)
const char *NET_NS = "hubnet";      // Wi-Fi 저장 자리
const char *NAME_NS = "hubname";    // 보드 이름 저장 자리
const char *BOARD_NS = "hubboard";  // 등록한 보드 저장 자리

const uint8_t MAX_BOARDS = 16;
const uint8_t MAX_CH = 8;                         // i2r-04: 입력 8, 출력 8
const unsigned long OFFLINE_MS = 150000UL;        // 보드는 60초마다 상태를 보낸다. 2.5배 동안 없으면 끊김
const unsigned long ST_AFTER_HELLO_MS = 6000UL;   // 보드가 접속 직후 5초 동안은 명령을 무시한다
const unsigned long ST_EVERY_MS = 3600000UL;      // 모든 보드에 시간 다시 맞추기: 1시간
const uint8_t NAME_MAX_BYTES = 60;                // 이름 하나 최대 길이 (한글 약 20자)
const unsigned long IN_HOLD_MS = 1500;            // 켜진 입력을 화면에 최소 이만큼 보여 준다 (화면 1초 주기보다 길게)

String topicIn, topicOut;
struct HttpSlot;  // 아래 "웹서버"에 있다. Arduino가 맨 위에 만드는 함수 선언이 이 이름을 알도록 미리 적는다

// ======================================================================
// MQTT 서버 (PicoMQTT). 접속, 끊김을 알기 위해 이어받는다
// ======================================================================
void onClientGone(const char *clientId);

class HubMqtt : public PicoMQTT::ServerLocalSubscribe {
 protected:
  void on_connected(const char *clientId) override { Serial.printf("[MQTT] 접속: %s\n", clientId); }
  void on_disconnected(const char *clientId) override {
    Serial.printf("[MQTT] 끊김: %s\n", clientId);
    onClientGone(clientId);
  }
};
HubMqtt mqtt;
NetworkServer webServer(80);  // 홈페이지 (아래 "웹서버"의 작은 HTTP 서버가 씀)
I2R_Time itime;
bool mqttStarted = false;

// ======================================================================
// 보드 목록
// ======================================================================
struct Board {
  bool used = false;
  char mac[18] = "";
  String type, ver;
  uint8_t ins = 0, outs = 0;
  bool sensor = false, sim = false;
  uint8_t in[MAX_CH] = {0}, out[MAX_CH] = {0};
  unsigned long inOnAt[MAX_CH] = {0};  // 입력이 켜진 때 (짧게 누른 입력도 화면에 IN_HOLD_MS 동안 보이게)
  float temp = NAN, humi = NAN;
  bool online = false;
  unsigned long seen = 0;
  unsigned long stDue = 0;  // 이때 시간을 맞춘다 (0 = 없음)
  String names[1 + MAX_CH * 2];
  bool namesLoaded = false;
  bool saved = false;  // 등록 목록에 저장했는지
};
Board boards[MAX_BOARDS];

// 지웠지만 아직 접속해 있는 보드의 MAC. 보내오는 상태를 무시한다. 접속이 끊기거나 새로 접속(hello)하면 여기서 빠져 자동 등록된다
char removed[MAX_BOARDS][18];
uint8_t removedCount = 0;

String macKey(const char *mac) {  // NVS 키 (15자 제한): "A0B765CD4D40"
  String k = mac;
  k.replace(":", "");
  return k;
}

uint8_t nameCount(const Board &b) { return 1 + b.ins + b.outs; }

String defaultName(const Board &b, uint8_t i) {
  if (i == 0) {
    String k = macKey(b.mac);
    return (b.type.length() ? b.type : String("보드")) + " " + k.substring(8);  // "i2r-03 4D40"
  }
  if (i <= b.ins) return "입력 " + String(i);
  return "출력 " + String(i - b.ins);
}

// 저장된 이름을 읽는다. 입출력 수를 안 뒤에 (hello 또는 첫 상태) 부른다
void loadNames(Board &b) {
  for (uint8_t i = 0; i < nameCount(b); i++) b.names[i] = defaultName(b, i);
  Preferences p;
  if (p.begin(NAME_NS, true)) {
    String key = macKey(b.mac);
    String s = p.isKey(key.c_str()) ? p.getString(key.c_str(), "") : "";
    p.end();
    JsonDocument doc;
    if (s.length() && !deserializeJson(doc, s) && doc.is<JsonArray>()) {
      JsonArray a = doc.as<JsonArray>();
      for (uint8_t i = 0; i < nameCount(b) && i < a.size(); i++) {
        String v = a[i] | "";
        if (v.length()) b.names[i] = v;
      }
    }
  }
  b.namesLoaded = true;
}

void saveNames(const Board &b) {
  JsonDocument doc;
  JsonArray a = doc.to<JsonArray>();
  for (uint8_t i = 0; i < nameCount(b); i++) a.add(b.names[i]);
  String s;
  serializeJson(doc, s);
  Preferences p;
  if (p.begin(NAME_NS, false)) {
    p.putString(macKey(b.mac).c_str(), s);
    p.end();
  }
}

bool isRemoved(const char *mac) {
  for (uint8_t i = 0; i < removedCount; i++)
    if (!strcasecmp(removed[i], mac)) return true;
  return false;
}

void unRemove(const char *mac) {
  for (uint8_t i = 0; i < removedCount; i++) {
    if (strcasecmp(removed[i], mac)) continue;
    removedCount--;
    if (i != removedCount) strcpy(removed[i], removed[removedCount]);
    return;
  }
}

// 등록한 보드를 저장한다. 내용이 그대로면 쓰지 않는다. 가상 보드(시뮬레이터)는 저장하지 않는다
// {"b":[[MAC,종류,버전,입력 수,출력 수,센서], ...]}
void saveBoards() {
  JsonDocument doc;
  JsonArray bs = doc["b"].to<JsonArray>();
  for (auto &b : boards) {
    if (!b.used || b.ins + b.outs == 0) continue;
    b.saved = true;
    if (b.sim) continue;
    JsonArray a = bs.add<JsonArray>();
    a.add(b.mac); a.add(b.type); a.add(b.ver); a.add(b.ins); a.add(b.outs); a.add(b.sensor ? 1 : 0);
  }
  String s;
  serializeJson(doc, s);
  Preferences p;
  if (!p.begin(BOARD_NS, false)) return;
  String old = p.isKey("list") ? p.getString("list", "") : "";
  if (s != old && p.putString("list", s) == 0) Serial.println("[보드] 등록 목록을 저장하지 못했습니다.");
  p.end();
}

Board *findBoard(const char *mac, bool create) {
  if (!mac || strlen(mac) != 17) return nullptr;
  for (auto &b : boards)
    if (b.used && !strcasecmp(b.mac, mac)) return &b;
  if (!create || isRemoved(mac)) return nullptr;  // 지운 보드는 다시 접속할 때까지 받지 않는다
  for (auto &b : boards) {
    if (b.used) continue;
    b = Board();
    b.used = true;
    strncpy(b.mac, mac, 17);
    b.mac[17] = '\0';
    for (char *c = b.mac; *c; c++) *c = toupper(*c);
    Serial.printf("[보드] 새 보드 %s\n", b.mac);
    return &b;
  }
  // 칸이 모두 찼으면 가장 오래 소식이 없던 끊긴 보드 자리를 쓴다
  Board *old = nullptr;
  for (auto &b : boards)
    if (!b.online && (!old || b.seen < old->seen)) old = &b;
  if (!old) return nullptr;
  old->used = false;
  return findBoard(mac, true);
}

void setCounts(Board &b, uint8_t ins, uint8_t outs) {
  ins = min<uint8_t>(ins, MAX_CH);
  outs = min<uint8_t>(outs, MAX_CH);
  if (b.namesLoaded && b.ins == ins && b.outs == outs) return;
  b.ins = ins;
  b.outs = outs;
  loadNames(b);
}

// 켤 때: 저장한 등록 목록을 "끊김"으로 되살린다. 보드가 접속하면 연결됨이 된다
void loadBoards() {
  Preferences p;
  if (!p.begin(BOARD_NS, true)) return;  // 아직 등록한 보드가 없다
  String s = p.isKey("list") ? p.getString("list", "") : "";
  p.end();
  JsonDocument doc;
  if (s.length() == 0 || deserializeJson(doc, s)) return;
  int n = 0;
  for (JsonArrayConst a : doc["b"].as<JsonArrayConst>()) {
    Board *b = findBoard(a[0] | "", true);
    if (!b) continue;
    b->type = a[1] | "";
    b->ver = a[2] | "";
    b->sensor = (a[5] | 0) == 1;
    setCounts(*b, a[3] | 0, a[4] | 0);
    b->saved = true;
    n++;
  }
  Serial.printf("[보드] 등록된 보드 %d대\n", n);
}

void markSeen(Board &b) {
  if (!b.online) Serial.printf("[보드] %s 연결됨\n", b.mac);
  b.online = true;
  b.seen = millis();
}

void onClientGone(const char *clientId) {
  unRemove(clientId);  // 지운 보드: 다음에 접속하면 다시 등록한다
  Board *b = findBoard(clientId, false);  // 보드의 client id는 MAC (protocol.md 2장)
  if (b && b->online) {
    b->online = false;
    Serial.printf("[보드] %s 끊김\n", b->mac);
  }
}

// ======================================================================
// 보드에 보내고 답 기다리기 (한 번에 하나: 웹 요청이 차례로 처리된다)
// ======================================================================
struct Wait {
  bool active = false;
  uint32_t id = 0;
  char mac[18] = "";
  bool gotState = false;
  String err;
  // 목록 모으기
  bool collecting = false;
  String kind;   // "bio", "sch", "bs"
  long key = 0;  // bio: n, sch: pi
  String ts;     // bs: "temp" / "humi"
  unsigned long lastLine = 0;
  JsonDocument items;
} wait;
uint32_t nextId = 1;

void publishIn(JsonDocument &doc) {
  String s;
  serializeJson(doc, s);
  mqtt.publish(topicIn.c_str(), s.c_str());
}

void pump() {
  mqtt.loop();
  delay(1);
}

const char *normTs(const char *ts) {
  if (!strcmp(ts, "temp") || !strcmp(ts, "temperature")) return "temp";
  if (!strcmp(ts, "humi") || !strcmp(ts, "humidity")) return "humi";
  return "";
}

// 목록 한 줄을 화면 모양(items의 한 칸)으로. 같은 번호가 다시 오면 바꿔 넣는다
void addListItem(JsonObjectConst j) {
  JsonDocument one;
  const char *keyName;
  if (wait.kind == "bio") {
    JsonObjectConst p = j["ps"][0];
    if (p.isNull()) return;
    one["sI"] = p["sI"];
    one["tr"] = p["tr"];
    one["d"] = p["d"];
    one["du"] = p["du"];
    one["m"] = p["m"];
    one["n"] = p["n"];
    one["v"] = p["v"];
    keyName = "sI";
  } else if (wait.kind == "sch") {
    one["index"] = j["index"];
    one["start"] = j["start"];
    one["end"] = j["end"];
    one["rm"] = j["rm"];
    one["dw"] = j["dw"];
    keyName = "index";
  } else {
    JsonObjectConst p = j["ps"][0];
    one["sI"] = j["sI"];
    one["tr"] = j["tr"];
    one["tv"] = j["tv"];
    one["d"] = j["d"];
    one["du"] = j["du"];
    one["m"] = p["m"];
    one["n"] = p["n"];
    one["v"] = p["v"];
    keyName = "sI";
  }
  JsonArray a = wait.items.as<JsonArray>();
  for (size_t i = 0; i < a.size(); i++) {
    if (a[i][keyName] == one[keyName]) {
      a[i].set(one.as<JsonObjectConst>());
      wait.lastLine = millis();
      return;
    }
  }
  a.add(one.as<JsonObjectConst>());
  wait.lastLine = millis();
}

// ======================================================================
// 보드가 보낸 메시지 (i2r/local/out)
// ======================================================================
void onOut(const char *payload) {
  JsonDocument d;
  if (deserializeJson(d, payload) || !d.is<JsonObject>()) return;
  JsonObjectConst j = d.as<JsonObjectConst>();
  const char *fr = j["fr"] | (j["m"] | "");
  const char *c = j["c"] | "";
  if (!strcmp(c, "hello")) unRemove(fr);  // 지운 보드가 새로 접속했다: 자동 등록
  Board *b = findBoard(fr, true);
  if (!b) return;
  JsonVariantConst id = j["id"];
  bool myId = wait.active && !id.isNull() && id.as<uint32_t>() == wait.id && !strcasecmp(fr, wait.mac);

  if (!*c) {  // 상태 메시지 (protocol.md 4.1)
    JsonArrayConst in = j["in"], out = j["out"];
    if (b->type.length() == 0) b->type = j["t"] | "";
    setCounts(*b, in.size(), out.size());
    for (uint8_t i = 0; i < b->ins && i < in.size(); i++) {
      uint8_t v = in[i].as<int>() ? 1 : 0;
      if (v && !b->in[i]) b->inOnAt[i] = millis() | 1;  // 꺼짐 → 켜짐
      b->in[i] = v;
    }
    for (uint8_t i = 0; i < b->outs && i < out.size(); i++) b->out[i] = out[i].as<int>() ? 1 : 0;
    b->temp = j["temp"].is<float>() ? j["temp"].as<float>() : NAN;
    b->humi = j["humi"].is<float>() ? j["humi"].as<float>() : NAN;
    if (!isnan(b->temp)) b->sensor = true;
    markSeen(*b);
    if (!b->saved) saveBoards();  // 새 보드: 자동 등록
    if (myId) wait.gotState = true;
    return;
  }
  if (!strcmp(c, "lw")) {
    if (j["on"].as<int>() == 1) markSeen(*b);
    else if (b->online) { b->online = false; Serial.printf("[보드] %s 끊김 (lw)\n", b->mac); }
    return;
  }
  if (!strcmp(c, "hello")) {
    b->type = j["t"] | "";
    b->ver = j["ver"] | "";
    b->sim = j["sim"].as<int>() == 1;
    b->sensor = false;
    for (JsonVariantConst s : j["sensors"].as<JsonArrayConst>())
      if (!strcmp(s | "", "temp")) b->sensor = true;
    b->namesLoaded = false;  // 기본 이름에 보드 종류가 들어가므로 다시 읽는다
    setCounts(*b, j["in"] | 0, j["out"] | 0);
    markSeen(*b);
    saveBoards();  // 새 보드면 자동 등록, 아는 보드면 바뀐 것(버전 등)만
    b->stDue = millis() + ST_AFTER_HELLO_MS;
    Serial.printf("[보드] hello %s %s %s (입력 %u, 출력 %u)\n", b->mac, b->type.c_str(), b->ver.c_str(), b->ins, b->outs);
    return;
  }
  markSeen(*b);
  if (!strcmp(c, "err")) {
    if (myId) wait.err = j["code"] | "err";
    return;
  }
  // 목록 줄: bio, sch, bs (o = list)
  if (wait.collecting && !strcasecmp(fr, wait.mac) && !strcmp(j["o"] | "", "list") && wait.kind == c) {
    if (wait.kind == "bio" && j["n"].as<long>() != wait.key) return;
    if (wait.kind == "sch" && j["pi"].as<long>() != wait.key) return;
    if (wait.kind == "bs" && wait.ts != normTs(j["ts"] | "")) return;
    addListItem(j);
  }
}

// ======================================================================
// 시간: 인터넷(NTP)으로 맞추고, 없으면 화면의 "동기화". 허브 시계를 모든 보드에 st로 보낸다
// ======================================================================
enum TimeSrc : uint8_t { T_NONE, T_SAVED, T_NTP, T_WEB };
TimeSrc timeSrc = T_NONE;
unsigned long ntpAt = 0, stAllAt = 0;

const char *timeSrcName() {
  switch (timeSrc) {
    case T_SAVED: return "saved";
    case T_NTP: return "ntp";
    case T_WEB: return "web";
    default: return "none";
  }
}
long ntpAgoSec() { return ntpAt ? (long)((millis() - ntpAt) / 1000) : -1; }

void sendTime(const char *mac) {
  if (!itime.valid()) return;
  JsonDocument doc;
  doc["c"] = "st";
  doc["m"] = mac;
  doc["epoch"] = (long long)itime.now();  // 현지 시각 epoch (protocol.md 5.2)
  doc["tz"] = itime.tz();
  publishIn(doc);
}

void timeUpdate() {
  itime.update();
  if (esp_sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {  // 읽으면 다시 비워진다
    bool first = timeSrc != T_NTP;
    timeSrc = T_NTP;
    ntpAt = millis();
    Serial.printf("[시간] 인터넷 시간: %s\n", itime.text().c_str());
    if (first) { sendTime("*"); stAllAt = millis(); }
  }
  unsigned long now = millis();
  for (auto &b : boards) {
    if (b.used && b.stDue && (long)(now - b.stDue) >= 0) {
      b.stDue = 0;
      if (b.online) sendTime(b.mac);
    }
  }
  if (now - stAllAt >= ST_EVERY_MS) {
    stAllAt = now;
    sendTime("*");
  }
}

// ======================================================================
// 화면에 주는 상태 (standalone의 /state와 같은 이름)
// ======================================================================
void fillHubTime(JsonObject s) {
  s["time"] = itime.valid() ? itime.text() : String("");
  s["tz"] = itime.tz();
  s["tsrc"] = timeSrcName();
  s["ntpAgo"] = ntpAgoSec();
}

void fillBoard(Board &b, JsonObject s) {
  if (!b.namesLoaded) loadNames(b);
  s["m"] = b.mac;
  s["t"] = b.type;
  s["ver"] = b.ver;
  s["online"] = b.online;
  s["sim"] = b.sim;
  JsonArray nm = s["name"].to<JsonArray>();
  for (uint8_t i = 0; i < nameCount(b); i++) nm.add(b.names[i]);
  JsonArray in = s["in"].to<JsonArray>();
  for (uint8_t i = 0; i < b.ins; i++) {  // 짧게 켜졌다 꺼진 입력도 IN_HOLD_MS 동안 켜짐으로 (화면은 1초마다 읽음)
    bool held = b.inOnAt[i] && millis() - b.inOnAt[i] < IN_HOLD_MS;
    in.add(b.in[i] || held ? 1 : 0);
  }
  JsonArray out = s["out"].to<JsonArray>();
  JsonArray rem = s["remain"].to<JsonArray>();
  for (uint8_t i = 0; i < b.outs; i++) {
    out.add(b.out[i]);
    rem.add(0);  // 남은 시간은 프로토콜에 없다 (보드가 보내지 않음)
  }
  s["sensor"] = b.sensor;
  if (!isnan(b.temp)) s["temp"] = b.temp;
  if (!isnan(b.humi)) s["humi"] = b.humi;
  fillHubTime(s);
  s["ip"] = "";
}

void setErr(JsonDocument &res, const char *re, const char *code, const char *mac) {
  res.clear();
  res["c"] = "err";
  res["m"] = mac;
  res["re"] = re;
  res["code"] = code;
}

// ======================================================================
// 웹 명령 처리 (POST /api/cmd)
// ======================================================================
void beginWait(const char *mac) {
  wait.active = true;
  wait.id = nextId++;
  strncpy(wait.mac, mac, 17);
  wait.mac[17] = '\0';
  wait.gotState = false;
  wait.err = "";
  wait.collecting = false;
}

// 받은 명령을 id를 붙여 그대로 보낸다
void forward(JsonObjectConst j) {
  JsonDocument doc;
  doc.set(j);
  doc["id"] = wait.id;
  publishIn(doc);
}

// 상태 답(같은 id) 또는 err를 기다린다
bool waitState(unsigned long ms) {
  unsigned long t0 = millis();
  while (millis() - t0 < ms) {
    pump();
    if (wait.gotState || wait.err.length()) return true;
  }
  return false;
}

// 목록 줄을 모은다. 첫 줄을 firstMs 동안, 그 뒤로는 줄 사이 0.7초 조용하면 끝 (보드는 0.2초 간격으로 보냄)
void collect(unsigned long firstMs) {
  unsigned long t0 = millis();
  while (millis() - t0 < 15000) {
    pump();
    if (wait.err.length()) return;
    size_t n = wait.items.as<JsonArray>().size();
    if (n == 0 && millis() - t0 >= firstMs) return;
    if (n > 0 && millis() - wait.lastLine >= 600) return;
  }
}

void startCollect(const char *kind, JsonObjectConst j) {
  wait.collecting = true;
  wait.kind = kind;
  wait.key = wait.kind == "sch" ? j["pi"].as<long>() : j["n"].as<long>();
  wait.ts = normTs(j["ts"] | "");
  wait.items.clear();
  wait.items.to<JsonArray>();
  wait.lastLine = 0;
}

// bio, sch, bs: 작업을 보내고, 목록을 모아 standalone 모양({"items":[...]})으로 돌려준다
void ruleCmd(const char *c, JsonObjectConst j, Board &b, JsonDocument &res) {
  const char *o = j["o"] | "";
  bool isList = !strcmp(o, "list");
  bool schAuto = !strcmp(c, "sch") && (!strcmp(o, "insert") || !strcmp(o, "delete"));  // 보드가 목록을 다시 보냄
  startCollect(c, j);
  forward(j);
  collect(isList || schAuto ? 900 : 400);  // 다른 작업은 답이 없다. err가 오는지 0.4초 본다
  if (wait.err.length()) return setErr(res, c, wait.err.c_str(), b.mac);
  if (!isList && !schAuto) {  // 목록을 다시 묻는다
    JsonDocument q;
    q["c"] = c;
    q["o"] = "list";
    q["m"] = b.mac;
    if (!strcmp(c, "sch")) q["pi"] = j["pi"];
    else if (!strcmp(c, "bio")) q["n"] = j["n"];
    else q["ts"] = wait.ts;
    startCollect(c, j);
    wait.id = nextId++;
    q["id"] = wait.id;
    publishIn(q);
    collect(900);
    if (wait.err.length()) return setErr(res, c, wait.err.c_str(), b.mac);
  }
  res.clear();
  res["c"] = c;
  res["o"] = "list";
  res["m"] = b.mac;
  if (!strcmp(c, "sch")) res["pi"] = j["pi"];
  else if (!strcmp(c, "bio")) res["n"] = j["n"];
  else res["ts"] = wait.ts;
  JsonArray items = res["items"].to<JsonArray>();
  for (JsonVariantConst it : wait.items.as<JsonArrayConst>()) items.add(it);
}

// st: 허브 시계를 맞추고 모든 보드에 보낸다
void cmdSt(JsonObjectConst j) {
  JsonVariantConst tz = j["tz"];
  if (tz.isNull()) tz = j["tzOffset"];
  JsonVariantConst epoch = j["epoch"];
  long z = tz.is<long>() ? tz.as<long>() : itime.tz();
  if (z < -12 * 3600 || z > 14 * 3600) return;
  if (epoch.is<double>() && itime.setEpoch((time_t)epoch.as<double>(), z)) {
    if (timeSrc != T_NTP) timeSrc = T_WEB;
    Serial.printf("[시간] 화면에서 동기화: %s\n", itime.text().c_str());
  } else if (tz.is<long>()) {
    itime.setTz(z);
    Preferences p;
    if (p.begin("i2r", false)) { p.putLong("tz_offset", z); p.end(); }
  }
  sendTime("*");
  stAllAt = millis();
}

// name: {"c":"name","m":MAC,"name":[보드, 입력..., 출력...]}
bool cmdName(JsonObjectConst j, Board &b, JsonDocument &res) {
  JsonArrayConst a = j["name"];
  if (a.isNull() || a.size() != nameCount(b)) { setErr(res, "name", "bad_v", b.mac); return false; }
  String tmp[1 + MAX_CH * 2];
  for (uint8_t i = 0; i < nameCount(b); i++) {
    String s = a[i] | "";
    s.trim();
    if (s.length() > NAME_MAX_BYTES) { setErr(res, "name", "too_long", b.mac); return false; }
    tmp[i] = s.length() ? s : defaultName(b, i);
  }
  for (uint8_t i = 0; i < nameCount(b); i++) b.names[i] = tmp[i];
  saveNames(b);
  return true;
}

// remove: {"c":"remove","m":MAC} 보드를 목록에서 지운다. 보드에는 아무것도 보내지 않는다 (보드 안의 규칙은 그대로)
void cmdRemove(Board &b, JsonDocument &res) {
  String mac = b.mac;
  if (b.online && !isRemoved(b.mac)) {  // 접속해 있으면 다음 상태 메시지로 바로 되살아나지 않게
    if (removedCount >= MAX_BOARDS) unRemove(removed[0]);
    strcpy(removed[removedCount++], b.mac);
  }
  Serial.printf("[보드] %s 지움\n", b.mac);
  b = Board();
  saveBoards();
  res.clear();
  res["c"] = "remove";
  res["m"] = mac;
}

void handleCmd(const String &body, JsonDocument &res) {
  JsonDocument in;
  if (body.length() > 1024) return setErr(res, "?", "too_long", "");
  if (deserializeJson(in, body) || !in.is<JsonObject>()) return setErr(res, "?", "json", "");
  JsonObjectConst j = in.as<JsonObjectConst>();
  const char *c = j["c"] | "";
  const char *m = j["m"] | "";
  Board *b = findBoard(m, false);
  if (!b) return setErr(res, *c ? c : "?", *m ? "no_board" : "no_m", m);

  if (!strcmp(c, "st") || !strcmp(c, "setTime")) {
    cmdSt(j);
    res.clear();
    fillBoard(*b, res.to<JsonObject>());
    return;
  }
  if (!strcmp(c, "name")) {
    if (cmdName(j, *b, res)) { res.clear(); fillBoard(*b, res.to<JsonObject>()); }
    return;
  }
  if (!strcmp(c, "remove")) return cmdRemove(*b, res);
  if (!b->online) return setErr(res, c, "offline", b->mac);

  beginWait(b->mac);
  bool cali = !strcmp(c, "bs") && (!strcmp(j["o"] | "", "cali") || !strcmp(j["o"] | "", "calibration"));
  if (!strcmp(c, "gs") || !strcmp(c, "so") || cali) {
    forward(j);
    if (!waitState(3000)) setErr(res, c, "timeout", b->mac);
    else if (wait.err.length()) setErr(res, c, wait.err.c_str(), b->mac);
    else { res.clear(); fillBoard(*b, res.to<JsonObject>()); }
  } else if (!strcmp(c, "bio") || !strcmp(c, "sch") || !strcmp(c, "bs")) {
    ruleCmd(c, j, *b, res);
  } else {
    setErr(res, *c ? c : "?", "unknown", b->mac);
  }
  wait.active = false;
  wait.collecting = false;
}

// ======================================================================
// 웹서버
// ======================================================================
int onlineCount() {
  int n = 0;
  for (auto &b : boards) if (b.used && b.online) n++;
  return n;
}

// 작은 HTTP 서버: 연결을 여러 개(MAX_HTTP) 함께 받아 둔다.
// ESP32 기본 WebServer는 한 번에 한 연결만 처리하고, 요청이 없는 연결(브라우저가 미리 열어 두는 연결)을
// 5초 동안 기다리며 다른 요청을 받지 않는다. 그러면 화면이 1초마다 읽는 상태가 몇 초씩 끊긴다.
// 여기서는 요청이 다 들어온 연결부터 처리하고, 조용한 연결은 HTTP_IDLE_MS 뒤에 닫는다.
const uint8_t MAX_HTTP = 8;
const unsigned long HTTP_IDLE_MS = 5000;
const size_t HTTP_MAX_REQ = 4096;

struct HttpSlot {
  bool used = false;
  NetworkClient c;
  String buf;
  unsigned long t0 = 0;
};
HttpSlot http[MAX_HTTP];

void httpHead(NetworkClient &c, int code, const char *type, size_t len, const char *cache) {
  c.printf("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nCache-Control: %s\r\nConnection: close\r\n\r\n",
           code, code == 200 ? "OK" : "Not Found", type, (unsigned)len, cache);
}

void httpBody(NetworkClient &c, const uint8_t *data, size_t len) {
  while (len > 0 && c.connected()) {  // 큰 파일(홈페이지, 로고)은 나눠 보낸다
    size_t n = c.write(data, min<size_t>(len, 1436));
    if (n == 0) break;
    data += n;
    len -= n;
  }
}

void httpJson(NetworkClient &c, JsonDocument &doc) {
  String s;
  serializeJson(doc, s);
  httpHead(c, 200, "application/json; charset=utf-8", s.length(), "no-store");
  httpBody(c, (const uint8_t *)s.c_str(), s.length());
}

void apiState(JsonDocument &doc) {
  JsonObject h = doc["hub"].to<JsonObject>();
  h["ver"] = VERSION;
  h["host"] = String(HOST_NAME) + ".local";
  h["ip"] = WiFi.localIP().toString();
  h["group"] = GROUP;
  h["online"] = onlineCount();
  fillHubTime(h);
  JsonArray a = doc["boards"].to<JsonArray>();
  for (auto &b : boards)
    if (b.used && b.ins + b.outs > 0) fillBoard(b, a.add<JsonObject>());
}

// 요청 하나 처리 (method, path, body)
void httpRoute(NetworkClient &c, const String &method, String path, const String &body) {
  int q = path.indexOf('?');
  if (q >= 0) path = path.substring(0, q);
  if (method == "GET" && path == "/") {
    size_t len = strlen_P(PAGE_HTML);
    httpHead(c, 200, "text/html; charset=utf-8", len, "no-store");
    httpBody(c, (const uint8_t *)PAGE_HTML, len);
  } else if (method == "GET" && path == "/logo.png") {
    httpHead(c, 200, "image/png", LOGO_PNG_LEN, "max-age=86400");
    httpBody(c, LOGO_PNG, LOGO_PNG_LEN);
  } else if (method == "GET" && path == "/api/state") {
    JsonDocument doc;
    apiState(doc);
    httpJson(c, doc);
  } else if (method == "POST" && path == "/api/cmd") {
    JsonDocument res;
    handleCmd(body, res);
    httpJson(c, res);
  } else {
    const char *msg = "없는 주소입니다";
    httpHead(c, 404, "text/plain; charset=utf-8", strlen(msg), "no-store");
    c.print(msg);
  }
}

// 받은 내용이 요청 하나로 다 모였으면 처리하고 true
bool httpTry(HttpSlot &s) {
  int he = s.buf.indexOf("\r\n\r\n");
  if (he < 0) return false;
  int sp1 = s.buf.indexOf(' '), sp2 = s.buf.indexOf(' ', sp1 + 1);
  if (sp1 < 0 || sp2 < 0) return true;  // 이상한 요청: 닫는다
  String method = s.buf.substring(0, sp1), path = s.buf.substring(sp1 + 1, sp2);
  size_t clen = 0;
  String head = s.buf.substring(0, he);
  head.toLowerCase();
  int k = head.indexOf("\r\ncontent-length:");
  if (k >= 0) clen = head.substring(k + 17, head.indexOf("\r\n", k + 2)).toInt();
  if (s.buf.length() < he + 4 + clen) return false;  // 본문이 아직 다 오지 않았다
  httpRoute(s.c, method, path, s.buf.substring(he + 4, he + 4 + clen));
  return true;
}

void httpClose(HttpSlot &s) {
  s.c.stop();
  s.c = NetworkClient();
  s.buf = "";
  s.used = false;
}

void httpUpdate() {
  // 새 연결 받기. 칸이 없으면 가장 오래된 연결을 닫는다
  while (webServer.hasClient()) {
    NetworkClient nc = webServer.accept();
    HttpSlot *slot = nullptr, *oldest = nullptr;
    for (auto &s : http) {
      if (!s.used) { slot = &s; break; }
      if (!oldest || s.t0 < oldest->t0) oldest = &s;
    }
    if (!slot) { httpClose(*oldest); slot = oldest; }
    slot->used = true;
    slot->c = nc;
    slot->c.setNoDelay(true);
    slot->buf = "";
    slot->t0 = millis();
  }
  for (auto &s : http) {
    if (!s.used) continue;
    while (s.c.available() && s.buf.length() < HTTP_MAX_REQ) s.buf += (char)s.c.read();
    if (httpTry(s) || s.buf.length() >= HTTP_MAX_REQ || !s.c.connected() || millis() - s.t0 > HTTP_IDLE_MS)
      httpClose(s);
  }
}

void setupWeb() { webServer.begin(); }

// ======================================================================
// Wi-Fi: USB로 받은 si → 없으면 secrets.h
// ======================================================================
String wifiSsid, wifiPw;

void loadWifi() {
  Preferences p;
  if (p.begin(NET_NS, true)) {
    wifiSsid = p.isKey("ssid") ? p.getString("ssid", "") : "";
    wifiPw = p.isKey("pw") ? p.getString("pw", "") : "";
    p.end();
  }
  if (wifiSsid.length() == 0) {
    wifiSsid = WIFI_SSID;
    wifiPw = WIFI_PASSWORD;
  }
}

// {"c":"si","ssid":"..","password":".."}: Wi-Fi만 저장한다. mqttBroker 등 다른 칸은 쓰지 않는다
void applySi(const String &text) {
  JsonDocument doc;
  if (deserializeJson(doc, text)) { Serial.println("{\"c\":\"si\",\"ok\":false,\"err\":\"json\"}"); return; }
  String ssid = doc["ssid"] | "";
  ssid.trim();
  if (ssid.length() == 0) { Serial.println("{\"c\":\"si\",\"ok\":false,\"err\":\"ssid\"}"); return; }
  String pw = doc["password"] | "";
  Preferences p;
  if (!p.begin(NET_NS, false)) { Serial.println("{\"c\":\"si\",\"ok\":false,\"err\":\"nvs\"}"); return; }
  p.clear();
  p.putString("ssid", ssid);
  p.putString("pw", pw);
  p.end();
  Serial.println("{\"c\":\"si\",\"ok\":true}");
  Serial.printf("[Wi-Fi] 설정을 저장했습니다: \"%s\". 다시 시작합니다.\n", ssid.c_str());  // 비밀번호는 찍지 않는다
  Serial.flush();
  delay(1000);
  ESP.restart();
}

// ======================================================================
// 블루투스로 Wi-Fi 받기 (ble.ino), SW3 공장 초기화
// ======================================================================
void bleSetup(const char *board, const String &mac);  // ble.ino: Wi-Fi 정보가 없을 때 블루투스로 받기
void bleLoop();
bool bleActive();

const int STATUS_LED = 48;  // i2r-05 보드의 RGB LED

// 상태 LED (PLC, Otto 와 같은 규칙)
//   켜질 때와 Wi-Fi 가 연결되지 않았을 때: 빨간 불 계속 켜짐
//   Wi-Fi 에 연결되고 MQTT 서버가 돌면: 빨간 불이 1초에 한 번 깜박임
//   블루투스로 Wi-Fi 를 기다리는 동안: 파랗게 빠르게(0.2초) 깜박임
void updateLed() {
  static unsigned long at = 0;
  static bool on = true;
  if (bleActive()) {
    if (millis() - at < 100) return;
    at = millis();
    on = !on;
    rgbLedWrite(STATUS_LED, 0, 0, on ? 40 : 0);
    return;
  }
  if (WiFi.status() != WL_CONNECTED || !mqttStarted) {
    if (!on) rgbLedWrite(STATUS_LED, 40, 0, 0);
    on = true;
    return;
  }
  if (millis() - at < 500) return;
  at = millis();
  on = !on;
  rgbLedWrite(STATUS_LED, on ? 40 : 0, 0, 0);
}

// SW3 (i2r-05 보드: GPIO41 또는 GPIO16, 누르면 LOW. Otto 와 같은 자리)
//   짧게 누르면 Wi-Fi 설정만 지우고, 3초 이상 누르면 등록한 보드와 이름까지 지운 뒤 다시 시작한다.
//   다시 시작하면 Wi-Fi 정보가 없으므로 블루투스 대기가 된다.
//   누르는 동안 LED 가 빨갛게 켜져 있고, 3초가 지나면 빠르게 깜박인다 (길게 눌렀다는 표시). 손을 떼면 그때 지운다.
const int RESET_PIN1 = 41, RESET_PIN2 = 16;
bool resetPressed() { return digitalRead(RESET_PIN1) == LOW || digitalRead(RESET_PIN2) == LOW; }
void resetLed(bool on) { rgbLedWrite(STATUS_LED, on ? 40 : 0, 0, 0); }  // 누르는 동안 빨간 LED

void checkFactoryReset() {
  if (!resetPressed()) return;
  // 누르는 동안 LED 를 켜 두고, 3초가 지나면 빠르게(0.2초) 깜박여 "길게 눌렀음"을 알린다. 손을 떼면 그때 지운다
  unsigned long t0 = millis();
  resetLed(true);
  while (resetPressed()) {
    unsigned long now = millis() - t0;
    if (now >= 3000) resetLed((now / 100) % 2 == 0);
    delay(10);
  }
  unsigned long held = millis() - t0;
  if (held < 100) return;  // 잡음 (LED 는 다음 표시에서 제자리로 돌아온다)
  resetLed(true);
  Preferences p;
  if (held >= 3000) {
    Serial.println("[초기화] 3초 이상: 등록한 보드와 이름까지 모두 지웁니다");
    for (const char *ns : {BOARD_NS, NAME_NS}) {
      p.begin(ns, false);
      p.clear();
      p.end();
    }
  }
  p.begin(NET_NS, false);
  p.clear();
  p.end();
  Serial.println("[초기화] Wi-Fi 설정을 지웠습니다. 다시 시작하면 블루투스로 Wi-Fi 를 기다립니다.");
  Serial.flush();
  delay(1000);
  ESP.restart();
}

void serialUpdate() {
  static String buf;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n') {
      buf.trim();
      if (buf.startsWith("{")) {
        JsonDocument head;
        deserializeJson(head, buf);
        if (!strcmp(head["c"] | "", "si")) applySi(buf);
        else Serial.println("[허브] USB에서는 si(Wi-Fi 설정)만 받습니다.");
      }
      buf = "";
    } else if (ch != '\r') {
      if (buf.length() < 600) buf += ch;
      else buf = "";
    }
  }
}

void wifiUpdate() {
  static bool was = false;
  static unsigned long lastTry = 0;
  if (wifiSsid.length() == 0) {
    if (millis() - lastTry >= 10000) {
      lastTry = millis();
      Serial.println("[Wi-Fi] 설정이 없습니다. USB로 {\"c\":\"si\",\"ssid\":\"..\",\"password\":\"..\"} 를 보내세요.");
      if (bleActive()) Serial.println("        또는 i2r.link 펌웨어 화면의 [설정만 다시 보내기 (블루투스)] 로 보내세요.");
    }
    return;
  }
  bool now = WiFi.status() == WL_CONNECTED;
  if (now && !was) {
    Serial.println();
    Serial.printf("[허브] Wi-Fi 연결됨 \"%s\" (RSSI %d dBm)\n", wifiSsid.c_str(), WiFi.RSSI());  // setup-board.ps1이 이 글자를 찾는다
    if (!mqttStarted) {
      mqtt.begin();
      mqttStarted = true;
    }
    static bool mdns = false;
    if (!mdns && MDNS.begin(HOST_NAME)) {
      MDNS.addService("http", "tcp", 80);
      MDNS.addService("mqtt", "tcp", 1883);
      mdns = true;
    }
    Serial.printf("  홈페이지: http://%s.local  또는  http://%s\n", HOST_NAME, WiFi.localIP().toString().c_str());
    Serial.printf("  MQTT 서버: %s.local:1883, 그룹 %s\n\n", HOST_NAME, GROUP);
  } else if (!now && was) {
    Serial.println("[Wi-Fi] 끊김. 다시 연결합니다.");
    lastTry = millis();
  }
  was = now;
  if (!now && millis() - lastTry >= 30000) {
    lastTry = millis();
    Serial.printf("[Wi-Fi] \"%s\" 연결 시도 중...\n", wifiSsid.c_str());
    WiFi.disconnect();
    WiFi.begin(wifiSsid.c_str(), wifiPw.c_str());
  }
}

// 소식이 오래 없는 보드는 끊김으로
void offlineCheck() {
  static unsigned long at = 0;
  if (millis() - at < 5000) return;
  at = millis();
  for (auto &b : boards) {
    if (b.used && b.online && millis() - b.seen > OFFLINE_MS) {
      b.online = false;
      Serial.printf("[보드] %s 소식 없음 (끊김)\n", b.mac);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(RESET_PIN1, INPUT_PULLUP);
  pinMode(RESET_PIN2, INPUT_PULLUP);
  rgbLedWrite(STATUS_LED, 40, 0, 0);  // 켜지면 빨간 불 (연결되면 updateLed() 가 깜박인다)
  Serial.println();
  Serial.printf("==== i2r-server local: i2r-05 현장 서버 허브 (%s) ====\n", VERSION);
  topicIn = String("i2r/") + GROUP + "/in";
  topicOut = String("i2r/") + GROUP + "/out";

  itime.begin();
  if (itime.restored() || itime.valid()) timeSrc = T_SAVED;

  loadBoards();
  mqtt.subscribe(topicOut, [](const char *payload) { onOut(payload); });
  loadWifi();
  WiFi.setHostname(HOST_NAME);
  WiFi.mode(WIFI_STA);  // 네트워크(lwIP)를 먼저 켠다. 그 전에 웹서버를 시작하면 멈춘다
  setupWeb();
  if (wifiSsid.length()) {
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.begin(wifiSsid.c_str(), wifiPw.c_str());
    Serial.printf("[Wi-Fi] \"%s\" 연결 시도 중...\n", wifiSsid.c_str());
  } else {
    // MAC 은 칩에서 바로 읽는다. Wi-Fi 가 아직 시작되기 전이라 WiFi.macAddress() 는 00:00:00:00:00:00 을 준다
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char macText[18];
    snprintf(macText, sizeof(macText), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    bleSetup("i2r-hub", macText);  // 블루투스로 Wi-Fi 정보를 기다린다 (USB 로 넣어도 된다)
  }
}

void loop() {
  wifiUpdate();
  if (mqttStarted) mqtt.loop();
  httpUpdate();
  timeUpdate();
  offlineCheck();
  serialUpdate();
  bleLoop();  // 블루투스로 받은 Wi-Fi 정보 (Wi-Fi 정보가 없을 때만 켜져 있다)
  updateLed();
  checkFactoryReset();  // SW3
}

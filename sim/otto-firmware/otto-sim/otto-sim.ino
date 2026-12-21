// otto-sim.ino: Otto 시뮬레이터에 붙는 실제 로봇 프로그램 (동작 확인용)
//
// Otto 시뮬레이터(i2r-server/sim, http://localhost:8000/otto)와 같은 MQTT 서버, 같은 그룹에 붙어서
// 가상 Otto 와 똑같은 명령을 받고 똑같이 답한다. 그래서 화면에서 만든 동작을 실제 로봇에서 바로 확인할 수 있다.
//
//   standalone(i2r-server/standalone/i2r-otto)과는 다른 프로그램이다.
//   standalone 은 보드가 웹서버가 되어 otto.local 화면, AI 대화, 라디오, 음악 등을 모두 한다.
//   이 프로그램은 동작만 한다: 웹 화면, AI 대화, 라디오, 음악, 조명, OLED 눈, 순찰은 없다.
//   Wi-Fi 설정은 같은 자리(NVS "i2riot")에 있어서 standalone 으로 다시 바꿔도 이어진다.
//
// [받는 명령] (i2r-server/protocol.md 10장, 가상 Otto sim/otto_board.py 와 같음)
//   ot   동작: wf wb wl wr / sf sb sl sr / rf rb rl rr / dn dl dr / od / stop, du(초, 0 = stop까지), sp(40~200%)
//        pose: 모터 4개를 바로 정하기 (yl 45~180, yr 0~145, fl fr -400~400). 0.5초 말이 없으면 발을 멈춘다
//   om   내 동작: save, play, list, del (키프레임 [ms, yl, yr, fl, fr], SPIFFS 에 8칸)
//   oc   보정: get, set, save, p0, p90, restore, clear (standalone 의 [로봇 맞추기]와 같음)
//   gs, st 는 I2R_Link 가 처리한다. 동작 명령(ot, om, oc)에는 m(이 로봇 MAC)이 꼭 있어야 한다.
//   순찰(pt)은 거리 센서가 필요해서 이 프로그램에는 없다 (err bad_action).
//
// [설정] USB 로만 받는다 (protocol.md 5.3):
//   {"c":"si","ssid":"공유기","password":"비밀번호","mqttBroker":"test.mosquitto.org","mqttPort":1883,"g":"sim-xxxx"}
//   보내는 도구: 시뮬레이터 화면의 [USB로 로봇에 프로그램 쓰기], 또는 sim/setup-board.ps1
//   i2r.link 서버는 넣을 수 없다 (공식 펌웨어 전용).
//
// [안전]
//   - MQTT 로 시작한 동작은 MQTT 연결이 끊기면 멈춘다.
//   - 켠 뒤 5초 동안 온 명령, 다른 로봇(MAC)에게 간 명령은 버린다 (I2R_Link).
//   - 공장 초기화 스위치(SW3): 짧게 누르면 Wi-Fi·서버 설정을 지우고, 3초 이상이면 내 동작(SPIFFS)까지 지운다.
//
// [보드 설정] ESP32S3 Dev Module, Flash 16MB, Partition Scheme "Custom"(이 폴더의 partitions.csv),
//   PSRAM "OPI PSRAM", USB CDC On Boot "Disabled" (보드의 USB 는 CH340 이라 켜면 COM 포트로 말이 오가지 않는다)
//   FQBN esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=custom,PSRAM=opi
// [필요한 라이브러리] I2R_IoT(0.3.0 이상), OttoI2R(1.1.1 이상), ArduinoJson 7, PubSubClient
//
// motion.h, clip.h 는 standalone/i2r-otto 의 복사본이다. 그쪽 동작을 고치면 여기도 같이 맞춘다.

#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "SPIFFS.h"
#include "esp_system.h"
#include <I2R_IoT.h>  // I2R_Net(Wi-Fi, MQTT, USB 설정), I2R_Link(프로토콜), I2R_Time
#include <OttoI2R.h>  // Otto 동작

const char *BOARD_TYPE = "i2r-otto";
const char *VERSION = "otto-sim-0.1.0";

I2R_Time itime;
I2R_Net net;
I2R_Link i2r(net, &itime);
Preferences preferences;

// 상태 LED (GPIO48): 서버에 접속되면 1초에 한 번 깜박이고, 아니면 계속 켜 둔다
const int ledPin = 48;
void statusLed(bool on) { rgbLedWrite(ledPin, on ? 40 : 0, 0, 0); }

// ======================================================================
// motion.h, clip.h 가 쓰는 이름 (standalone 과 같은 이름으로 이어 준다)
// ======================================================================
bool serialReply = false;      // USB 로 받은 명령이면 답도 USB 로
bool commandViaMqtt = false;   // 지금 처리하는 명령이 MQTT 로 왔는지
JsonDocument replyId;          // MQTT 명령의 id (답에 같은 id 를 붙인다, protocol.md 1.2)

struct WifiCompat {
  String mac;
  void publishOut(const String &json) {
    if (serialReply) {
      Serial.println(json);
      return;
    }
    if (!net.mqttConnected()) return;
    JsonDocument doc;
    if (deserializeJson(doc, json)) return;
    if (!replyId.isNull() && doc["id"].isNull()) doc["id"] = replyId.as<JsonVariantConst>();
    i2r.send(doc);  // fr(내 MAC)을 붙여 out 토픽으로
  }
} wifi;

// 이 프로그램에 없는 기능 (motion.h 가 부르는 이름만 둔다)
bool chatBusy() { return false; }  // AI 대화 없음
void lightDemoBegin() {}           // OTTO 데모의 LED 데모 없음 (동작만 한다)
void lightDemoEnd() {}
void patrolReset() {}              // 순찰 없음: handleCommand 에서 pt 를 먼저 막는다
void patrolRun();

#include "motion.h"
#include "clip.h"

void patrolRun() { otto.stop(); }

// ======================================================================
// 명령
// ======================================================================
bool moveByMqtt = false;  // 지금 동작을 MQTT 로 시작했는지 (MQTT 가 끊기면 멈춘다)

bool handleCommand(const String &c, JsonDocument &doc) {
  if (c == "ot") {
    String a = doc["a"] | "";
    if (a == "pt") { otto.ack(a, false, "bad_action"); return true; }  // 순찰은 standalone 에만 있다
    if (a == "pose") ottoPose(doc);
    else otto.command(a, doc["du"] | OTTO_DEFAULT_SEC, doc["sp"] | OTTO_SPEED_DEFAULT);
    moveByMqtt = commandViaMqtt && otto.current != nullptr;
    return true;
  }
  if (c == "om") {
    clipCommand(doc);
    moveByMqtt = commandViaMqtt && otto.current != nullptr;
    return true;
  }
  if (c == "oc") { ottoCalCommand(doc); return true; }
  return false;
}

// I2R_Link 가 거른(MAC, 접속 직후 5초) 뒤 넘겨 주는 MQTT 명령. 모르는 명령이면 false → err unknown
bool onCommand(const char *c, JsonObjectConst j, JsonVariantConst id) {
  JsonDocument doc;
  doc.set(j);
  replyId.set(id);
  commandViaMqtt = true;
  if (strcmp(c, "ot") || strcmp(j["a"] | "", "pose")) Serial.printf("[받음] %s %s\n", c, (const char *)(j["a"] | ""));  // pose 는 1초에 10번쯤 와서 찍지 않는다
  bool ok = handleCommand(String(c), doc);
  commandViaMqtt = false;
  replyId.clear();
  return ok;
}

// 상태 메시지 (protocol.md 4.1, 가상 Otto 와 같은 모양): a 지금 동작, left 남은 초(stop 까지 계속이면 -1)
void fillState(JsonObject s) {
  s["ver"] = VERSION;
  s["a"] = otto.current ? otto.current->code : "";
  long left = 0;
  if (otto.current) left = otto.endless ? -1 : max(0L, (long)(otto.until - millis()) / 1000);
  s["left"] = left;
}

// USB: si 는 I2R_Net 이 저장하고 다시 시작한다. 나머지 JSON 은 MQTT 와 같게 처리하고 답은 USB 로.
void serialLoop() {
  static String line;
  while (Serial.available()) {
    char ch = (char)Serial.read();
    if (ch == '\n' || ch == '\r') {
      line.trim();
      if (line.length() > 1 && line[0] == '{') {
        JsonDocument doc;
        if (deserializeJson(doc, line)) {
          Serial.println("{\"c\":\"err\",\"re\":\"?\",\"code\":\"json\"}");
        } else {
          String c = doc["c"] | "";
          if (c == "si") {
            Serial.println("받은 명령: si (내용은 기록하지 않음)");
            net.inject(line.c_str(), I2R_FROM_USB);
          } else if (c == "gs") {
            JsonDocument res;
            fillState(res.to<JsonObject>());
            res["m"] = wifi.mac; res["t"] = BOARD_TYPE; res["e"] = net.group(); res["fr"] = wifi.mac;
            serializeJson(res, Serial);
            Serial.println();
          } else {
            serialReply = true;
            if (!handleCommand(c, doc)) Serial.println("{\"c\":\"err\",\"re\":\"" + c + "\",\"code\":\"unknown\"}");
            serialReply = false;
          }
        }
      }
      line = "";
    } else if (line.length() < 1200) {
      line += ch;
    } else {
      line = "";
    }
  }
}

// ======================================================================
// 공장 초기화 스위치 (SW3: GPIO41 또는 GPIO16, 누르면 LOW)
// ======================================================================
const int RESET_PIN1 = 41, RESET_PIN2 = 16;
bool resetPressed() { return digitalRead(RESET_PIN1) == LOW || digitalRead(RESET_PIN2) == LOW; }

void checkFactoryReset() {
  if (!resetPressed()) return;
  unsigned long t0 = millis();
  statusLed(true);
  while (resetPressed()) {
    unsigned long now = millis() - t0;
    if (now >= 3000) statusLed((now / 100) % 2 == 0);  // 3초가 지나면 빠르게 깜박여 "길게 눌렀음"을 알린다
    delay(10);
  }
  unsigned long held = millis() - t0;
  if (held < 100) return;
  if (held >= 3000) {
    Serial.println("[초기화] 3초 이상: 내 동작(SPIFFS)까지 지웁니다");
    SPIFFS.format();
  }
  Preferences p;
  p.begin("i2riot", false);
  p.clear();
  p.end();
  Serial.println("[초기화] Wi-Fi·서버 설정을 지웠습니다. 다시 시작합니다.");
  delay(1000);
  ESP.restart();
}

// ======================================================================
// 접속 표시와 안전
// ======================================================================
void onConnected() {
  Serial.printf("[Otto] 서버 접속됨: %s:%u, 그룹 %s, MAC %s\n", net.broker().c_str(), net.port(), net.group().c_str(), wifi.mac.c_str());
  Serial.println("[Otto] 시뮬레이터 화면(http://localhost:8000/otto)의 로봇 목록에 이 MAC 이 나타납니다.");
}

void connectionLoop() {
  static unsigned long at = 0;
  static bool on = true;
  if (net.mqttConnected()) {
    if (millis() - at >= 500) { at = millis(); statusLed(on = !on); }
  } else if (!on) {
    statusLed(on = true);
  }
  // MQTT 로 시작한 동작은 연결이 끊기면 멈춘다 (화면이 멈춤을 보낼 수 없으므로)
  if (moveByMqtt && otto.current && net.mqttConfigured() && !net.mqttConnected()) {
    Serial.println("[안전] MQTT 연결이 끊겨 멈춥니다");
    otto.stop();
    moveByMqtt = false;
  }
  if (!otto.current) moveByMqtt = false;
  // 지금 동작(a)이 바뀌면 상태를 보낸다 (I2R_Link 는 입출력, 센서 변화만 스스로 알아챈다)
  static const OttoAction *lastAct = nullptr;
  if (otto.current != lastAct) { lastAct = otto.current; i2r.markDirty(); }
}

// ======================================================================
void setup() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  delay(300);
  pinMode(RESET_PIN1, INPUT_PULLUP);
  pinMode(RESET_PIN2, INPUT_PULLUP);
  statusLed(true);

  itime.begin();
  otto.setup();  // 저장된 보정값 (standalone 과 같은 자리 "ottocal")

  if (!SPIFFS.begin()) {  // 내 동작 저장 자리
    Serial.println("SPIFFS 를 처음 준비합니다 (포맷)...");
    // 결과 줄은 펌웨어 설치 화면이 읽는다. "포맷 완료"/"포맷 실패" 글자를 바꾸지 말 것.
    if (SPIFFS.format()) {
      Serial.println("✅ SPIFFS 포맷 완료 → 재부팅합니다...");
      delay(500);
      ESP.restart();
    } else {
      Serial.println("💥 SPIFFS 포맷 실패 - 내 동작 저장을 쓸 수 없습니다");
    }
  }

  i2r.setBoard(BOARD_TYPE, VERSION, 0, 0);  // Otto 는 입력, 출력이 없다
  i2r.addControl("ot");                      // m 없이 오면 err no_m
  i2r.addControl("om");
  i2r.addControl("oc");
  i2r.setLog(false);                         // pose 가 1초에 10번쯤 와서 [받음]은 onCommand 가 줄여서 찍는다
  i2r.onState(fillState);
  i2r.onCommand(onCommand);
  i2r.onConnect(onConnected);
  i2r.begin();
  net.setSerialSetup(false);  // USB 는 serialLoop 가 읽는다 (si 는 net.inject 로 넘긴다)
  net.begin();
  wifi.mac = net.mac();

  Serial.println();
  Serial.printf("==== Otto 시뮬레이터용 프로그램 %s ====\n", VERSION);
  Serial.printf("보드 %s, MAC %s, 그룹 %s\n", BOARD_TYPE, wifi.mac.c_str(), net.group().c_str());
  if (!net.configured()) {
    Serial.println("[설정] Wi-Fi 정보가 없습니다. 시뮬레이터 화면의 [USB로 로봇에 프로그램 쓰기] 또는 sim/setup-board.ps1 로 보내세요.");
  } else if (!net.mqttConfigured()) {
    Serial.println("[설정] MQTT 서버가 없습니다. 시뮬레이터에 붙으려면 서버와 그룹을 USB 로 보내세요.");
  } else {
    Serial.printf("서버 %s:%u, 토픽 %s / %s\n", net.broker().c_str(), net.port(), net.inTopic().c_str(), net.outTopic().c_str());
  }
}

void loop() {
  checkFactoryReset();
  serialLoop();
  net.update();   // 받은 MQTT 명령 → I2R_Link → onCommand
  i2r.update();   // 바뀌었으면 상태 보내기, 60초마다 살아 있음
  itime.update();
  otto.loop();    // 동작 한 걸음
  connectionLoop();
}

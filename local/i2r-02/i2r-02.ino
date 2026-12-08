// i2r-02.ino: i2r-02 현장 서버용 펌웨어 (i2r-server 그룹 ② local)
//
// i2r-server 펌웨어는 세 그룹으로 나뉜다. 이 파일은 ②이다.
//   ① standalone  보드 혼자 동작. 보드가 웹서버
//   ② local       현장 서버: PLC 여러 대 + i2r-05(MQTT 서버, 홈페이지)   ← 이 파일
//   ③ aws         아마존(AWS) 서버와 연결해 인터넷 너머에서 제어
//
// [하는 일]
//   같은 공유기에 있는 i2r-05 허브(http://i2r-hub.local)의 MQTT 서버에 접속한다.
//   허브 홈페이지에서 출력 켜고 끄기, 입력 규칙(bio), 스케줄(sch), 센서 트리거(bs), 보정을 한다.
//   규칙과 스케줄은 이 보드에 저장되고 이 보드가 직접 실행한다 (허브가 꺼져도 계속 동작).
//   다른 보드의 출력을 켜는 규칙은 허브의 MQTT 서버를 거쳐 그 보드에 so 명령을 보낸다 (protocol.md 8장).
//
// [허브 찾기] IP를 정하지 않는다. 허브 이름 i2r-hub.local 로 찾아 접속한다 (mDNS).
//   허브가 다른 IP를 받아도 다시 접속할 때 이름으로 새 IP를 찾는다. 공유기 설정이 필요 없다.
//
// [Wi-Fi 설정] USB로 {"c":"si","ssid":"..","password":"..","mqttBroker":"i2r-hub.local","g":"local"} 한 줄
//   (i2r-server/sim/setup-board.ps1 -Port COM3 -Broker i2r-hub.local -Group local 이 PC Wi-Fi로 자동으로 보냄).
//   서버(mqttBroker)나 그룹(g)을 비우고 보내면 이 펌웨어가 i2r-hub.local, local 을 넣는다.
//   그래서 i2r.link 펌웨어 화면에서 Wi-Fi 이름과 비밀번호만 보내도 허브에 붙는다.
//
// [나눠 맡기]
//   I2R_PLC_IoT (I2R_PLC 1.1.0 이상)  protocol.md의 so, bio, sch, bs, 목록, 규칙 저장, 보드끼리 연동
//   I2R_IoT (0.3.0 이상)              Wi-Fi, MQTT, hello, lw, gs, st, 상태 보내기
//   이 스케치                          허브 기본값(이름, 그룹) 넣기, 시작 안내
//
// [보드] 이 폴더는 i2r-02용이다. i2r-02, i2r-03, i2r-04 폴더의 소스는 아래 I2R_BOARD 한 줄만 다르다.
// [보드 설정] ESP32 Dev Module, Flash 8MB, Partition: Huge APP
//   arduino-cli compile --fqbn esp32:esp32:esp32:FlashSize=8M,PartitionScheme=huge_app i2r-02
// [필요한 라이브러리] I2R_PLC 1.1.0 이상, I2R_IoT 0.3.0 이상, PubSubClient, ArduinoJson
//
// [주의]
// - 같은 공유기에 붙은 사람은 누구나 허브 화면으로 릴레이를 켤 수 있다. 공용 Wi-Fi에서 쓰지 않는다.
// - 업로드하기 전에 릴레이에 연결된 장치가 켜져도 괜찮은지 확인한다 (저장된 스케줄이 바로 켤 수 있다).
// - 2.4GHz Wi-Fi만 된다.

#include <Preferences.h>
#include <I2R_PLC_IoT.h>

#ifndef I2R_BOARD
#define I2R_BOARD I2R_02  // 이 폴더의 보드 (i2r-02)
#endif

const char *VERSION = "local-0.1.2";
const char *HUB_HOST = "i2r-hub.local";  // 허브(i2r-05)의 이름. 허브의 HOST_NAME + ".local"
const char *HUB_GROUP = "local";         // 허브와 같은 그룹 (토픽 i2r/local/in, i2r/local/out)

I2R_PLC plc(I2R_BOARD);
I2R_Rules rules(plc);
I2R_PLC_IoT iot(plc, rules);

// Wi-Fi는 있는데 서버나 그룹이 비어 있으면 허브 기본값을 넣는다 (I2R_Net과 같은 저장 자리 "i2riot")
void fillHubDefaults() {
  Preferences p;
  if (!p.begin("i2riot", true)) return;  // 설정을 한 번도 받지 않았다
  bool hasWifi = p.isKey("ssid") && p.getString("ssid", "").length() > 0;
  bool noBroker = !p.isKey("broker") || p.getString("broker", "").length() == 0;
  bool noGroup = !p.isKey("group") || p.getString("group", "").length() == 0;
  p.end();
  if (!hasWifi || (!noBroker && !noGroup)) return;
  if (!p.begin("i2riot", false)) return;
  if (noBroker) {
    p.putString("broker", HUB_HOST);
    p.putUShort("port", 1883);
  }
  if (noGroup) p.putString("group", HUB_GROUP);
  p.end();
  Serial.printf("[local] 서버 %s, 그룹 %s 을(를) 기본값으로 넣었습니다.\n", noBroker ? HUB_HOST : "(그대로)",
                noGroup ? HUB_GROUP : "(그대로)");
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.printf("==== i2r-server local: %s 현장 서버용 (허브 %s) ====\n", plc.type(), HUB_HOST);
  fillHubDefaults();
  iot.setVersion(VERSION);
  iot.begin();  // Wi-Fi, MQTT는 기다리지 않는다. 연결이 없어도 규칙과 스케줄은 돈다
  Serial.printf("버전 %s. 허브 화면: http://%s\n", VERSION, HUB_HOST);
}

// 입력이 바뀌는 순간(켜짐, 꺼짐) 상태를 MQTT로 바로 보내고 시리얼에 한 줄로 알린다.
// I2R_Link는 0.2초 안의 변화를 모아 한 번에 보내므로, 그보다 짧게 누른 스위치는 "켜짐"이 한 번도 나가지 않을 수 있다.
// 허브는 켜진 입력을 화면에 1.5초 이상 보여 준다.
// 시리얼 예:  [입력] IN1 켜짐 → MQTT 보냄 i2r/local/out  in=[1,0,0,0]
void sendOnInputChange() {
  String what;
  for (uint8_t n = 1; n <= plc.inputCount(); n++) {
    if (plc.rising(n)) what += (what.length() ? ", IN" : "IN") + String(n) + " 켜짐";
    if (plc.falling(n)) what += (what.length() ? ", IN" : "IN") + String(n) + " 꺼짐";
  }
  if (what.length() == 0) return;

  String in = "[";
  for (uint8_t n = 1; n <= plc.inputCount(); n++) in += String(n > 1 ? "," : "") + (plc.input(n) ? "1" : "0");
  in += "]";

  if (iot.net().mqttConnected()) {
    iot.link().sendState();  // 여러 입력이 함께 바뀌어도 상태 한 번에 모두 들어 있다
    Serial.printf("[입력] %s → MQTT 보냄 %s  in=%s\n", what.c_str(), iot.net().outTopic().c_str(), in.c_str());
  } else {
    Serial.printf("[입력] %s → MQTT 접속 안 됨, 보내지 못함  in=%s\n", what.c_str(), in.c_str());
  }
}

void loop() {
  iot.update();         // 입력, 규칙, 시간, 통신을 모두 여기서 (delay 없이)
  sendOnInputChange();  // rising, falling은 방금 iot.update() 안의 plc.update()가 정한 값
}

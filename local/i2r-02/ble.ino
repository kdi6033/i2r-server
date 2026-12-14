// ble.ino - 블루투스로 Wi-Fi 정보 받기
//
// Wi-Fi 정보가 없을 때만 블루투스를 켠다. (처음 설치한 보드, 공장 초기화 버튼을 짧게 눌러 Wi-Fi 를 지운 뒤)
//   1) 보드가 "i2r-04-XXXX" 이름으로 블루투스 대기 (XXXX = MAC 끝 4자리, 보드 LED 가 빠르게 깜박인다)
//   2) i2r.link 펌웨어 화면의 [설정만 다시 보내기 (블루투스)] 에서 SSID, 비밀번호를 보낸다
//   3) {"c":"si","ssid":"..","password":".."} 를 받으면 USB 로 받을 때와 같은 applySi() 로 저장하고 다시 시작한다
// Wi-Fi 에 붙어 있을 때는 블루투스를 켜지 않는다 (메모리, 보안).
// 서비스, 특성 UUID 와 JSON 은 i2r.link 공식 펌웨어, i2r-otto standalone 과 같다. 웹은 이름이 "i2r" 로 시작하는 기기를 찾는다.
// i2r-02, i2r-03, i2r-04 폴더의 ble.ino 는 똑같다. 고칠 때는 세 폴더를 함께 고친다.
//
// ESP32 보드 패키지 4.0.0 부터 BLE 라이브러리가 새 API(BLE.begin, BLE.createServer)로 바뀌어서 둘 다 적었다.

#include <esp_arduino_version.h>
#if ESP_ARDUINO_VERSION_MAJOR >= 4
#include <BLE.h>
#else
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#endif

#define BLE_SERVICE_UUID "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define BLE_CHAR_UUID "beb5483e-36e1-4688-b7f5-ea07361b26a8"

void applySi(const String &text);  // 이 폴더의 i2r-0X.ino

String bleName;                      // i2r-04-XXXX (보드 이름 + MAC 끝 4자리)
static char bleBuf[600];             // 받은 JSON (블루투스 쪽 작업에서 받아 loop 에서 처리한다)
static volatile bool blePending = false;
static bool bleOn = false;

// 블루투스 작업(task)에서 불린다. 여기서 바로 저장하고 다시 시작하지 않고 loop 에 넘긴다.
static void bleReceived(const String &v) {
  if (v.length() == 0 || blePending) return;
  strlcpy(bleBuf, v.c_str(), sizeof(bleBuf));
  blePending = true;
}

#if ESP_ARDUINO_VERSION_MAJOR >= 4
static BLECharacteristic bleChr;

bool bleBegin() {
  if (!BLE.begin(bleName)) return false;
  BLEServer server = BLE.createServer();
  if (!server) return false;
  server.onConnect([](BLEServer s, const BLEConnInfo &c) { Serial.println("[블루투스] 연결됨"); });
  server.onDisconnect([](BLEServer s, const BLEConnInfo &c, uint8_t reason) {
    Serial.println("[블루투스] 끊김");
    s.startAdvertising();  // 다시 기다린다
  });
  BLEService svc = server.createService(BLEUUID(BLE_SERVICE_UUID));
  if (!svc) return false;
  bleChr = svc.createCharacteristic(BLEUUID(BLE_CHAR_UUID), BLEProperty::Read | BLEProperty::Write,
                                    BLEPermission::ReadWriteOpen);
  if (!bleChr) return false;
  bleChr.setValue("");
  bleChr.onWrite([](BLECharacteristic c, const BLEConnInfo &conn) { bleReceived(c.getStringValue()); });
  if (!server.start()) return false;
  // 광고에는 이름만 넣는다 (서비스 UUID 128비트까지 넣으면 31바이트를 넘어 이름이 잘린다. 웹은 이름으로 찾는다)
  BLEAdvertising adv = BLE.getAdvertising();
  adv.setName(bleName);
  adv.setScanResponse(true);
  return (bool)adv.start();
}
#else
class BleServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer *s) { Serial.println("[블루투스] 연결됨"); }
  void onDisconnect(BLEServer *s) {
    Serial.println("[블루투스] 끊김");
    BLEDevice::startAdvertising();  // 다시 기다린다
  }
};
class BleCharCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) { bleReceived(String(c->getValue().c_str())); }
};

bool bleBegin() {
  BLEDevice::init(bleName.c_str());
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new BleServerCb());
  BLEService *svc = server->createService(BLE_SERVICE_UUID);
  BLECharacteristic *chr = svc->createCharacteristic(
      BLE_CHAR_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
  chr->setValue("");
  chr->setCallbacks(new BleCharCb());
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE_UUID);
  adv->setScanResponse(true);  // 이름은 스캔 응답으로 나간다
  BLEDevice::startAdvertising();
  return true;
}
#endif

// setup() 에서 Wi-Fi 정보가 없을 때 부른다. board = "i2r-04" (plc.type())
void bleSetup(const char *board, const String &mac) {
  String m = mac;
  m.replace(":", "");
  bleName = String(board) + "-" + m.substring(m.length() - 4);
  bleOn = bleBegin();
  if (bleOn) {
    Serial.printf("[블루투스] \"%s\" 로 Wi-Fi 정보를 기다립니다. i2r.link 펌웨어 화면의 [설정만 다시 보내기 (블루투스)]를 누르세요.\n",
                  bleName.c_str());
  } else {
    Serial.println("[블루투스] 시작하지 못했습니다. USB(COM 포트)로 Wi-Fi 를 넣으세요.");
  }
}

bool bleActive() { return bleOn; }

// loop() 에서 부른다. 받은 것이 있으면 USB 와 같은 방법으로 저장한다 (저장되면 다시 시작한다).
void bleLoop() {
  if (!bleOn || !blePending) return;
  String text = bleBuf;
  blePending = false;
  // 비밀번호가 들어 있어 내용은 찍지 않는다
  Serial.printf("[블루투스] 받음 %d 바이트\n", (int)text.length());
  text.trim();
  applySi(text);  // 맞으면 저장하고 다시 시작한다 (여기로 돌아오지 않음)
  // 돌아왔으면 잘못된 값(SSID 없음 등)이다. 다시 기다린다.
}

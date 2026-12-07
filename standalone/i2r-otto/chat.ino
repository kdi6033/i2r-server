// ============================================================
// chat.ino - Otto AI 음성 대화 (마이크 → Gemini 한 번(듣기+대답) → Google TTS → 스피커)
//
// 응답을 빠르게 하려고 (standalone-0.1.5):
//  - 받아 적기(STT)와 대답(LLM)을 Gemini 한 번 부르기로 합쳤다. 음성을 보내면 "들은말/대답" 두 줄로 받는다.
//  - 모델은 gemini-2.5-flash. (2.5-flash-lite 는 새 사용자에게 막혀 404 가 나서 되돌렸다)
//  - 모델이 없다는 오류(404)는 다시 시도하지 않고 "AI 모델을 쓸 수 없습니다" 라고 알린다.
//  - 최대 녹음 시간은 6초. (말 끝을 놓쳐도 오래 기다리지 않는다)
//  - 녹음 끝의 무음은 0.2초만 남기고 잘라서 보낸다.
//  - 시리얼 모니터에 [시간] 줄로 단계별 걸린 시간을 찍는다 (말 끝 → AI 답 → 첫 소리).
// standalone-0.1.6:
//  - 말 시작/끝 기준을 주변 소음에 맞춰 저절로 바꾼다. [녹음] 줄에 소음, 기준, 말 크기를 찍는다.
//  - Gemini 전송을 연결 / 올리기 / 서버 생각 / 받기 로 나눠 [시간] 줄에 찍는다.
//  - 대답을 기다리는 동안 생각하는 눈(eyes.ino)과 "음~?" 생각 소리(SPIFFS /think1.wav, music.ino 태스크가 재생).
// standalone-0.1.7:
//  - 말을 시작하면 Gemini 서버에 미리 연결해 둔다 (다른 코어). 보낼 때 연결 시간(약 0.7초)이 빠진다.
//  - "들은말/대답" 이름표를 너그럽게 읽는다 (콜론, 별표, 띄어쓰기). "들은말"만 오면 인식 실패로 처리.
//  - Gemini 가 대답을 여러 조각으로 보내도 모두 이어 붙인다 (대답이 중간에 잘리던 문제).
//  - AI 모델을 gm 명령으로 바꾼다 (NVS 저장). Gemini 3 이후 모델은 thinkingLevel "minimal" 을 쓴다.
// standalone-0.1.8:
//  - 말 끝을 "최근 0.75초 중 85% 이상 조용하면" 으로 본다. 말 뒤에 짧게 튀는 잡음 때문에 6초를 채우던 문제.
//  - 응답을 기다리는 시간 20초 → 12초 (서버가 답하지 않으면 덜 기다리고 다시 보낸다).
//  - [소리 0.25초마다 평균:작은~큰] 줄: 녹음하는 동안 소리 크기를 찍는다 (말 끝을 놓칠 때 원인을 본다).
// standalone-0.1.9:
//  - 말 끝: 0.75초 평균이 끝 기준보다 작으면 끝 (비율만으로는 잡음 많은 곳에서 6초를 채웠다).
//  - 기본 모델 gemini-3.5-flash-lite (2026-12-04 비교: 2.5-flash 보다 서버 처리 평균 약 1.2초 빠름).
// standalone-0.1.10:
//  - 짧고 작은 소리(녹음 1.2초 미만, 최대 1200 미만)는 Gemini 에 보내지 않고 다시 듣는다 (잡음에 "다시 말씀해 주세요" 하던 문제).
//  - "네", "응" 같은 짧은 말도 받아 적게 지시한다. 두드림, 손뼉처럼 말이 아닌 소리는 Gemini 가 "들은말: 없음" 으로 답하고,
//    로봇은 아무 말 없이 다시 듣는다 (보드는 크기, 길이만으로 짧은 말과 두드림을 구별하기 어렵다).
// standalone-0.1.11:
//  - 대답 음성(TTS)이 끝나면 stopSong() 으로 TTS 연결을 닫는다. 열어 두면 TLS 가 내부 메모리를 붙잡는다
//    (i2r.link 펌웨어 2.4 에서는 이 때문에 미리 연결이 실패했다. standalone 도 같이 맞춘다).
//
// chatbot/llm/llm.ino 의 대화 흐름을 Otto 에 옮긴 것이다.
//  - 웹의 [AI 대화] 버튼이 보내는 lm 명령(v=1 켜기 / v=0 끄기)으로 켜고 끈다.
//  - 켜져 있는 동안 MQTT 는 계속 처리하고(정지·종료 명령을 받는다), 대화가 한 번 끝날 때마다
//    lr 메시지(내가 한 말 / 로봇의 답)를 웹으로 보낸다.
//  - Gemini API 키는 펌웨어에 들어 있지 않다. 웹의 [API 키]에서 입력하면 ak 명령으로 보드에 전달되어
//    NVS("cfg" 네임스페이스)에 저장되고, 부팅할 때 읽어 온다. 키를 웹으로 되돌려 보내지는 않는다.
//
// 하드웨어 연결 (llm.ino 와 같다):
//   [마이크 INMP441]            [스피커 MAX98357A]
//   GPIO  9 → SD (데이터)      GPIO 13 → DIN  (데이터)
//   GPIO  8 → SCK (클럭)       GPIO 12 → BCLK (클럭)
//   GPIO 10 → WS  (채널선택)   GPIO 11 → LRCLK(채널선택)
//   3.3V    → VDD               GPIO 14 → SD   (앰프 ON/OFF)
//   GND     → GND + L/R        3.3V    → VIN
//
// 주의: Arduino IDE 에서 Tools → PSRAM 을 "OPI PSRAM" 으로 선택해야 한다. (녹음 버퍼가 PSRAM 에 잡힌다)
// ============================================================

#include "Audio.h" // ESP32-audioI2S (schreibfaul1)
#include "NetworkClientSecure.h"
#include "driver/i2s_std.h" // 새 I2S 드라이버 (마이크) - legacy 충돌 방지
#include "mbedtls/base64.h"

// ── Gemini API 키 (NVS 에 저장. 펌웨어 파일에는 키가 들어 있지 않다) ──
String geminiKey; // 비어 있으면 AI 대화를 켤 수 없다 (err = "no_key")

// 키 확인 결과: 1 정상 / 0 거부됨(잘못된 키) / -1 확인 못 함(키 없음·Wi-Fi 없음·통신 오류)
int chatKeyCheck();
extern bool chatOn, chatWant; // 아래에서 정의한다
bool chatKeyCheckPending = false; // 부팅 직후 한 번 확인하려고 기다리는 중

// 부팅할 때 NVS 에서 키를 읽는다.
void chatLoadKey() {
  preferences.begin("cfg", true);
  geminiKey = preferences.getString("gemini", "");
  preferences.end();
  Serial.printf("[API 키] %s\n", geminiKey.isEmpty() ? "저장된 키가 없습니다" : "저장된 키가 있습니다");
}

// ak 명령: 키를 저장/삭제한다.  {"c":"ak","m":"..","k":"키"} 저장, "k":"" 삭제, "a":"get" 이면 설정 여부만 알려 준다.
// 응답에는 키를 넣지 않고 설정 여부(has)만 넣는다.
void chatKeyCommand(JsonDocument &doc) {
  const char *err = nullptr;

  if (!doc["k"].isNull()) {
    String k = doc["k"] | "";
    k.trim();
    if (k.length() == 0) {
      preferences.begin("cfg", false);
      preferences.remove("gemini");
      preferences.end();
      geminiKey = "";
      Serial.println("[API 키] 삭제했습니다");
    } else if (k.length() < 20 || k.length() > 120 ||
               strspn(k.c_str(), "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.") != k.length()) {
      err = "bad_param"; // 키는 영문자·숫자·-_. 만 쓰고 길이는 20~120자
    } else {
      preferences.begin("cfg", false);
      size_t n = preferences.putString("gemini", k);
      preferences.end();
      if (n == 0) {
        err = "nvs_fail";
      } else {
        geminiKey = k;
        Serial.printf("[API 키] 저장했습니다 (%d자)\n", (int)k.length()); // 키 자체는 출력하지 않는다
      }
    }
  }

  DynamicJsonDocument res(200);
  res["c"] = "ak";
  res["m"] = wifi.mac;
  res["ok"] = err ? 0 : 1;
  if (err)
    res["err"] = err;
  res["has"] = geminiKey.isEmpty() ? 0 : 1;
  if (!err && !geminiKey.isEmpty() && !doc["k"].isNull()) {
    if (chatOn || chatWant) {
      chatKeyCheckPending = true; // 대화 중에는 음성이 끊기지 않도록 확인을 미루고, 대화가 끝나면 한다 (응답에 kv 없음)
    } else {
      res["kv"] = chatKeyCheck(); // 방금 저장한 키가 Gemini 에서 받아들여지는지
    }
  }
  String out;
  serializeJson(res, out);
  wifi.publishOut(out);
}

#define CHAT_VOLUME 18 // AI 대화 음성 크기 (0~21)

// radio.ino (인터넷 라디오): 스피커를 같이 쓰므로 대화를 켜면 라디오를 끈다
void radioStopPlaying(bool notify);

// speak.ino (말하기): 스피커를 같이 쓰므로 대화를 켜면 말하기를 끈다
void speakStop(bool notify);

// light.ino (조명): 대화 상태를 LED 색으로 알린다. 녹색 = 목소리 입력 중, 빨간색 = 그 밖의 때
void lightChatColor(bool green);
void lightChatEnd();

#define GEMINI_HOST "generativelanguage.googleapis.com"

// 키 확인: 모델 목록 조회(GET) 한 번. 키 값은 로그에 남기지 않는다.
int chatKeyCheck() {
  if (geminiKey.isEmpty() || WiFi.status() != WL_CONNECTED)
    return -1;
  NetworkClientSecure *tls = new NetworkClientSecure;
  tls->setInsecure();
  tls->setTimeout(8);
  if (!tls->connect(GEMINI_HOST, 443)) {
    Serial.println("[API 키] 확인 실패 (네트워크) (통신 오류)");
    delete tls;
    return -1;
  }
  tls->printf("GET /v1beta/models?pageSize=1&key=%s HTTP/1.0\r\n", geminiKey.c_str());
  tls->printf("Host: %s\r\n\r\n", GEMINI_HOST);
  String status = "";
  unsigned long t = millis();
  while (millis() - t < 8000 && status.indexOf('\n') < 0) {
    while (tls->available() && status.indexOf('\n') < 0)
      status += (char)tls->read();
    if (!tls->connected() && !tls->available())
      break;
    delay(1);
  }
  tls->stop();
  delete tls;
  int sp = status.indexOf(' ');
  int code = sp > 0 ? status.substring(sp + 1, sp + 4).toInt() : 0;
  if (code == 200) {
    Serial.println("[API 키] 확인됨 (정상)");
    return 1;
  }
  if (code == 400 || code == 401 || code == 403) {
    Serial.printf("[API 키] 거부됨 (HTTP %d) (키 오류)\n", code);
    return 0;
  }
  Serial.println("[API 키] 확인 실패 (네트워크) (통신 오류)");
  return -1;
}
// AI 모델 (듣기+대답을 한 번에). 기본값은 아래, gm 명령으로 바꾸면 NVS("cfg" model)에 저장된다.
//   {"c":"gm","md":"gemini-3.5-flash-lite"}  바꾸기   {"c":"gm","md":""}  기본값으로   {"c":"gm"}  지금 모델 알려 주기
// 모델이 막히면(404) 펌웨어를 다시 올리지 않고 이 명령으로 바꾼다.
#define GEMINI_MODEL_DEFAULT "gemini-3.5-flash-lite"
String chatModel = GEMINI_MODEL_DEFAULT;

void chatLoadModel() {
  preferences.begin("cfg", true);
  chatModel = preferences.getString("model", GEMINI_MODEL_DEFAULT);
  preferences.end();
  Serial.printf("[AI 모델] %s\n", chatModel.c_str());
}

void chatModelCommand(JsonDocument &doc) {
  const char *err = nullptr;
  if (!doc["md"].isNull()) {
    String md = doc["md"] | "";
    md.trim();
    if (md.length() > 60 || strspn(md.c_str(), "abcdefghijklmnopqrstuvwxyz0123456789-._") != md.length()) {
      err = "bad_param"; // 모델 이름은 영문 소문자, 숫자, -._ 만
    } else {
      preferences.begin("cfg", false);
      if (md.length() == 0) preferences.remove("model");
      else preferences.putString("model", md);
      preferences.end();
      chatModel = md.length() ? md : String(GEMINI_MODEL_DEFAULT);
      Serial.printf("[AI 모델] %s 로 바꿨습니다\n", chatModel.c_str());
    }
  }
  DynamicJsonDocument res(200);
  res["c"] = "gm";
  res["m"] = wifi.mac;
  res["ok"] = err ? 0 : 1;
  if (err)
    res["err"] = err;
  res["md"] = chatModel;
  String out;
  serializeJson(res, out);
  wifi.publishOut(out);
}

#define API_RETRY_COUNT 3
#define API_RETRY_DELAY_MS 1500

// ── 마이크 핀 (INMP441) ──────────────────────────────────────
#define MIC_SD 9
#define MIC_SCK 8
#define MIC_WS 10

// ── 스피커 핀 (MAX98357A) ────────────────────────────────────
#define SPK_BCLK 12
#define SPK_LRC 11
#define SPK_DOUT 13
#define SPK_SD 14

// ── 녹음 및 VAD 설정 ─────────────────────────────────────────
#define SAMPLE_RATE 16000
#define MAX_REC_SECONDS 6 // 최대 6초 녹음 (주변 소리로 말 끝을 놓쳐도 6초에서 끊는다)
#define MAX_PCM_SIZE (SAMPLE_RATE * MAX_REC_SECONDS * 2)
#define MAX_WAV_SIZE (MAX_PCM_SIZE + 44)
#define MAX_B64_SIZE (MAX_WAV_SIZE * 4 / 3 + 8)

// 말 시작/끝 기준은 주변 소음에 맞춰 저절로 바뀐다 (A1). 아래 두 값은 가장 낮은 기준이다.
//  - 듣고 기다리는 동안 주변 소음(chatNoiseFloor)을 잰다.
//  - 시작 기준 = max(VAD_THRESHOLD, 소음 x 2)
//  - 무음 기준 = max(SILENCE_THRESHOLD, 소음 x 1.5, 이번 말의 가장 큰 소리 / 6)
//  - 말 끝은 최근 0.75초를 묶어서 본다. 아래 둘 중 하나면 말이 끝난 것.
//     ① 평균 소리 < 끝 기준 = max(SILENCE_THRESHOLD, 소음 x 2, 이번 말의 가장 큰 소리 / 4)
//     ② 조각의 85% 이상이 무음 기준보다 작음
//    (말이 끝난 뒤에도 잡음이 자꾸 튀는 곳이 있다. "한 번도 넘지 않아야" 로 보면 잡음 하나에
//     처음부터 다시 세느라 녹음이 최대 6초까지 간다. 2026-12-04 기록으로 확인.
//     ②만으로는 잡음이 15% 넘게 섞인 곳에서 여전히 6초를 채워서 ①을 더했다)
#define VAD_THRESHOLD 600        // 목소리 감지 최소 기준 (너무 민감하면 올린다)
#define SILENCE_THRESHOLD 400    // 무음 판단 최소 기준
#define VAD_MAX_THRESHOLD 4000   // 소음이 아주 커도 시작 기준은 여기까지만
#define QUIET_WIN 94             // 말 끝을 보는 창: 94조각 x 8ms = 약 0.75초
#define QUIET_PCT 85             // 창 안에서 이만큼(%) 조용하면 말 끝
int chatNoiseFloor = 0;          // 주변 소음 크기 (대화하는 동안 계속 고쳐 잰다)
volatile bool chatThinking = false; // 말이 끝나고 대답을 기다리는 중 (생각하는 눈, eyes.ino)
extern volatile int chatPreState; // 아래 "미리 연결하기" 에서 정의한다
#define THINK_SOUND_PATH "/think1.wav" // 생각 소리 "음~?" (대화를 켤 때 없으면 만든다)
#define SHORT_NOISE_MS 1200   // 이보다 짧고
#define SHORT_NOISE_PEAK 1200 // 가장 큰 소리도 이보다 작으면 잡음으로 보고 보내지 않는다 (말은 작게 해도 1500 안팎, 잡음은 1000 안팎)
#define SILENCE_KEEP_BYTES (SAMPLE_RATE * 2 / 5) // 끝 무음은 0.2초만 남기고 잘라서 보낸다 (올리는 양을 줄인다)

// ── 응답 시간 재기 (시리얼 모니터의 [시간] 줄) ──
unsigned long chatT0 = 0;      // 말이 끝난 것을 알아챈 시각
bool chatTimeFirstSound = false; // 첫 소리가 나온 시각을 아직 안 찍었으면 true

// ── 웹으로 보내는 대화 기록 크기 (MQTT 메시지는 300바이트 이하여야 한다) ──
#define LOG_USER_BYTES 90  // 내가 한 말 (한글 약 30자)
#define LOG_REPLY_BYTES 130 // 로봇의 답 (한글 약 43자)
#define TTS_MAX_CHARS 180   // 음성으로 읽는 최대 글자 수

// ── 대화 기록 (다중 턴) ───────────────────────────────────────
#define MAX_HISTORY 10 // 최대 대화 기록 턴 수
struct Turn {
  String user;
  String assistant;
};
Turn chatHistory[MAX_HISTORY];
int chatHistoryCount = 0;

// ── 버퍼 / 장치 ──────────────────────────────────────────────
uint8_t *wavBuf = nullptr;
char *b64Buf = nullptr;
Audio *chatAudio = nullptr; // 처음 대화를 켤 때 만든다 (평소에는 I2S 를 쓰지 않는다)
i2s_chan_handle_t mic_rx_chan = NULL;
bool chatHwReady = false; // 마이크/스피커를 한 번 초기화했는지

// ── 상태 ─────────────────────────────────────────────────────
enum ChatState { CHAT_RECORDING, CHAT_THINKING, CHAT_SPEAKING };
ChatState chatState = CHAT_SPEAKING;
bool chatOn = false;   // 대화 모드가 실제로 켜져 있는지
bool chatWant = false; // 웹이 요청한 상태 (lm 명령). 실제 전환은 chatLoop() 에서 한다.

// ============================================================
// 외부에서 쓰는 함수
// ============================================================
// lm 명령: 켜기/끄기 요청. 무거운 초기화는 chatLoop() 에서 한다 (MQTT 콜백 안에서 하지 않는다).
void chatSetEnabled(bool on) { chatWant = on; }

// 대화가 켜져 있거나 켜지는 중이면 true. (동작 명령 ot 를 막는 데 쓴다)
bool chatBusy() { return chatOn && chatWant; }

// ============================================================
// lm 응답 / lr 대화 기록을 웹으로 보낸다
// ============================================================
void chatAck(bool on, bool ok, const char *err = nullptr) {
  DynamicJsonDocument res(200);
  res["c"] = "lm";
  res["m"] = wifi.mac;
  res["v"] = on ? 1 : 0;
  res["ok"] = ok ? 1 : 0;
  if (err)
    res["err"] = err;
  String out;
  serializeJson(res, out);
  wifi.publishOut(out);
}

// UTF-8 문자를 자르지 않도록 maxBytes 이하로 줄인다. 잘렸으면 끝에 "…" 를 붙인다.
String utf8Truncate(const String &s, size_t maxBytes) {
  if (s.length() <= maxBytes)
    return s;
  size_t cut = maxBytes;
  while (cut > 0 && (((uint8_t)s[cut]) & 0xC0) == 0x80) // 문자 중간이면 앞으로 당긴다
    cut--;
  return s.substring(0, cut) + "…";
}

// 글자 수(한글 1자 = 1)로 줄인다. TTS 에 너무 긴 글을 보내지 않기 위해 쓴다.
String utf8TruncateChars(const String &s, int maxChars) {
  int chars = 0;
  for (size_t i = 0; i < s.length(); i++) {
    if ((((uint8_t)s[i]) & 0xC0) != 0x80) {
      if (chars == maxChars)
        return s.substring(0, i);
      chars++;
    }
  }
  return s;
}

// 대화 한 턴을 웹으로 알린다: {"c":"lr","m":"..","us":"내 말","tx":"로봇 답"}
void chatPublishLog(const String &user, const String &reply) {
  DynamicJsonDocument d(512);
  d["c"] = "lr";
  d["m"] = wifi.mac;
  d["us"] = utf8Truncate(user, LOG_USER_BYTES);
  d["tx"] = utf8Truncate(reply, LOG_REPLY_BYTES);
  String out;
  serializeJson(d, out);
  wifi.publishOut(out);
}

// ============================================================
// JSON 에 넣을 문자열 이스케이프 (따옴표, 줄바꿈 등이 들어 있어도 JSON 이 깨지지 않게)
// ============================================================
String jsonEscape(const String &s) {
  String r;
  r.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"') r += "\\\"";
    else if (c == '\\') r += "\\\\";
    else if (c == '\n') r += "\\n";
    else if (c == '\r') r += "\\r";
    else if (c == '\t') r += "\\t";
    else if ((uint8_t)c < 0x20) r += ' ';
    else r += c;
  }
  return r;
}

// ============================================================
// 마이크 초기화 (새 I2S 드라이버 - i2s_std.h)
// ============================================================
void setupMic() {
  i2s_chan_config_t chan_cfg =
      I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
  chan_cfg.auto_clear = true;
  ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, NULL, &mic_rx_chan));

  i2s_std_config_t std_cfg = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
      .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                  I2S_SLOT_MODE_MONO),
      .gpio_cfg =
          {
              .mclk = I2S_GPIO_UNUSED,
              .bclk = (gpio_num_t)MIC_SCK,
              .ws = (gpio_num_t)MIC_WS,
              .dout = I2S_GPIO_UNUSED,
              .din = (gpio_num_t)MIC_SD,
              .invert_flags =
                  {
                      .mclk_inv = false,
                      .bclk_inv = false,
                      .ws_inv = false,
                  },
          },
  };
  std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT; // INMP441: 왼쪽 채널

  ESP_ERROR_CHECK(i2s_channel_init_std_mode(mic_rx_chan, &std_cfg));
  ESP_ERROR_CHECK(i2s_channel_enable(mic_rx_chan));
  Serial.println("[OK] 마이크 초기화 완료");
}

// ============================================================
// WAV 헤더 작성 (44바이트)
// ============================================================
void writeWavHeader(uint8_t *buf, uint32_t pcmSize) {
  uint32_t fileSize = pcmSize + 36;
  uint32_t byteRate = SAMPLE_RATE * 2;
  uint16_t blockAlign = 2, bitsPerSample = 16, numChannels = 1;
  uint16_t audioFormat = 1;
  uint32_t fmtSize = 16, sampleRate = SAMPLE_RATE;

  memcpy(buf, "RIFF", 4);
  memcpy(buf + 4, &fileSize, 4);
  memcpy(buf + 8, "WAVE", 4);
  memcpy(buf + 12, "fmt ", 4);
  memcpy(buf + 16, &fmtSize, 4);
  memcpy(buf + 20, &audioFormat, 2);
  memcpy(buf + 22, &numChannels, 2);
  memcpy(buf + 24, &sampleRate, 4);
  memcpy(buf + 28, &byteRate, 4);
  memcpy(buf + 32, &blockAlign, 2);
  memcpy(buf + 34, &bitsPerSample, 2);
  memcpy(buf + 36, "data", 4);
  memcpy(buf + 40, &pcmSize, 4);
}

// ============================================================
// ① 자동 녹음 (VAD: 목소리가 들리면 시작, 조용해지면 종료)
//    녹음 중에도 MQTT 를 처리한다. 대화를 끄는 명령이 오면 바로 빠져나온다. (반환 0)
// ============================================================
size_t chatRecordAudio() {
  Serial.println("[녹음 대기] 말을 시작하면 자동으로 녹음됩니다...");
  lightChatColor(true); // 듣는 중(대기 + 녹음): 녹색

  int32_t raw[128];
  bool isRecording = false;
  uint32_t written = 0;
  uint8_t *pcmPtr = wavBuf + 44;
  static uint8_t quiet[QUIET_WIN]; // 최근 조각마다 조용했는지 (1 조용)
  static uint16_t lvl[QUIET_WIN];  // 최근 조각마다 소리 크기
  int qIdx = 0, qFilled = 0, qCount = 0;
  uint32_t lvlSum = 0;             // 최근 조각 소리 크기 합 (평균 = lvlSum / qFilled)
  int endThr = SILENCE_THRESHOLD;
  uint32_t trSum = 0;              // 기록용: 0.25초 동안 소리 크기 합
  uint32_t chunkBytes = 256;       // 조각 하나가 녹음에 차지하는 바이트 (128 샘플 x 2)
  int activeChunks = 0; // 유효 소리 유지 프레임 카운트
  int smooth = 0;       // 부드럽게 한 소리 크기 (최근 약 4조각 평균)
  int peak = 0;         // 이번 말에서 가장 큰 소리 (부드럽게 한 값)
  int startThr = VAD_THRESHOLD, silenceThr = SILENCE_THRESHOLD;
  bool endedBySilence = false;
  unsigned long recStart = 0;
  String trace;                 // 0.25초마다 소리 크기 (말 끝을 놓칠 때 원인을 본다)
  trace.reserve(600);
  int trMin = 99999, trMax = 0, trN = 0;
  int preWas = 0;

  while (written < MAX_PCM_SIZE) {
    size_t bytesRead = 0;
    i2s_channel_read(mic_rx_chan, raw, sizeof(raw), &bytesRead, portMAX_DELAY);

    // 약 8ms 마다 MQTT 를 처리한다 (정지/종료 명령, 하트비트)
    wifi.loop();
    if (!chatWant)
      return 0;

    // 소리 크기(RMS) 계산
    int64_t sumSq = 0;
    int samples = bytesRead / 4;
    if (samples <= 0)
      continue;
    for (int i = 0; i < samples; i++) {
      int16_t sample = (int16_t)(raw[i] >> 14);
      sumSq += sample * sample;
    }
    int rms = sqrt(sumSq / samples);
    smooth = smooth ? (smooth * 3 + rms) / 4 : rms;

    // 1. 녹음 대기 중: 주변 소음을 재고, 목소리가 들리면 시작
    if (!isRecording) {
      startThr = max(VAD_THRESHOLD, min(VAD_MAX_THRESHOLD, chatNoiseFloor * 2));
      if (rms > startThr) {
        isRecording = true;
        recStart = millis();
        peak = rms;
        chatPreconnect(); // 말하는 동안 Gemini 서버에 미리 연결해 둔다 (다른 코어에서)
        preWas = chatPreState;
        Serial.println("[녹음 시작] 목소리를 듣고 있습니다...");
      } else {
        // 소음은 천천히 따라간다 (약 16조각 = 0.13초 평균)
        chatNoiseFloor = chatNoiseFloor ? (chatNoiseFloor * 15 + rms) / 16 : rms;
      }
    }

    // 2. 녹음 진행 중
    if (isRecording) {
      if (smooth > peak)
        peak = smooth;
      silenceThr = max(SILENCE_THRESHOLD, max(chatNoiseFloor * 3 / 2, peak / 6));

      endThr = max(SILENCE_THRESHOLD, max(chatNoiseFloor * 2, peak / 4));

      // 소리 크기 기록: 0.25초(약 31조각)마다 "평균:가장 작은~가장 큰". 미리 연결이 끝난 곳에 표시
      if (rms < trMin) trMin = rms;
      if (rms > trMax) trMax = rms;
      trSum += rms;
      if (++trN >= 31) {
        trace += String(trSum / trN) + ":" + String(trMin) + "~" + String(trMax) + " ";
        trMin = 99999; trMax = 0; trN = 0; trSum = 0;
      }
      if (chatPreState != preWas) {
        preWas = chatPreState;
        if (preWas == 2) trace += "[연결됨] ";
        else if (preWas == 3) trace += "[연결실패] ";
      }
      if (rms > silenceThr)
        activeChunks++;

      for (int i = 0; i < samples && written < MAX_PCM_SIZE; i++) {
        int16_t sample = (int16_t)(raw[i] >> 14);
        memcpy(pcmPtr + written, &sample, 2);
        written += 2;
      }

      // 말 끝 확인: 최근 0.75초의 평균이 끝 기준보다 작거나, 85% 이상 조용하면 끝
      chunkBytes = samples * 2;
      uint8_t q = rms < silenceThr ? 1 : 0;
      uint16_t lv = rms > 65535 ? 65535 : rms;
      if (qFilled == QUIET_WIN) {
        qCount -= quiet[qIdx];
        lvlSum -= lvl[qIdx];
      } else {
        qFilled++;
      }
      quiet[qIdx] = q;
      lvl[qIdx] = lv;
      qCount += q;
      lvlSum += lv;
      qIdx = (qIdx + 1) % QUIET_WIN;
      bool lowAvg = qFilled == QUIET_WIN && lvlSum / QUIET_WIN < (uint32_t)endThr;
      bool mostlyQuiet = qFilled == QUIET_WIN && qCount * 100 >= QUIET_WIN * QUIET_PCT;
      if (lowAvg || mostlyQuiet) {
        Serial.printf("[녹음 종료] 말이 끝난 것을 감지했습니다. (%s, 0.75초 평균 %u, 끝 기준 %d)\n",
                      lowAvg ? "평균" : "비율", (unsigned)(lvlSum / QUIET_WIN), endThr);
        endedBySilence = true;
        // 창(0.75초)은 거의 조용했으니 창 앞까지 + 0.2초만 남긴다
        uint32_t winBytes = QUIET_WIN * chunkBytes;
        uint32_t keep = (written > winBytes ? written - winBytes : 0) + SILENCE_KEEP_BYTES;
        if (keep < written) {
          Serial.printf("[녹음] 끝 무음 %u KB 잘라냄\n", (unsigned)((written - keep) / 1024));
          written = keep;
        }
        break;
      }
    }
  }

  // 녹음 기준 기록 (말 끝을 놓치면 이 숫자로 원인을 본다)
  Serial.printf("[녹음] %s, 길이 %.1f초 | 주변 소음 %d, 시작 기준 %d, 무음 기준 %d, 끝 기준 %d, 말 최대 %d\n",
                endedBySilence ? "말 끝 감지" : "최대 시간에 닿아 끊음",
                (millis() - recStart) / 1000.0, chatNoiseFloor, startThr, silenceThr, endThr, peak);
  Serial.printf("[소리 0.25초마다 평균:작은~큰] %s\n", trace.c_str());

  // 1 chunk 가 약 8ms 이므로 activeChunks 가 15 미만이면 짧은 충격음으로 보고 무시한다.
  // (무시하면 바로 다시 듣기 상태가 되므로 녹색을 유지한다)
  if (activeChunks < 15) {
    Serial.println("[녹음 취소] 짧은 노이즈로 판단되어 무시합니다.");
    return 0;
  }
  // 짧고 작은 소리(물건 소리, 기침 등)도 보내지 않는다. Gemini 는 "다시 말씀해 주세요" 만 하고 1~4초를 기다리게 한다.
  // 녹음 길이에는 말 끝을 보는 0.75초가 들어 있어서 1.2초면 실제 소리는 약 0.45초다.
  unsigned long recMs = millis() - recStart;
  if (endedBySilence && recMs < SHORT_NOISE_MS && peak < SHORT_NOISE_PEAK) {
    Serial.printf("[녹음 취소] 짧고 작은 소리(%.1f초, 최대 %d)라 보내지 않고 다시 듣습니다.\n", recMs / 1000.0, peak);
    return 0;
  }

  lightChatColor(false); // 녹음이 끝났다: 빨간색 (AI 가 생각하고 답하는 동안)
  chatThinking = true;   // 생각하는 눈 (eyes.ino)
  if (SPIFFS.exists(THINK_SOUND_PATH))
    musicThinkPlay(THINK_SOUND_PATH); // "음~?" 생각 소리. 음악 태스크(다른 코어)가 재생하므로 전송과 함께 나온다

  writeWavHeader(wavBuf, written);
  return written + 44; // 헤더 포함 실제 파일 크기
}

// ============================================================
// ② Base64 인코딩
// ============================================================
size_t chatEncodeBase64(size_t wavLen) {
  size_t outLen = 0;
  mbedtls_base64_encode((unsigned char *)b64Buf, MAX_B64_SIZE, &outLen, wavBuf,
                        wavLen);
  b64Buf[outLen] = '\0';
  Serial.printf("[Base64] 완료: %d KB\n", outLen / 1024);
  return outLen;
}

// ============================================================
// 미리 연결하기: 사람이 말하는 동안 Gemini 서버와 보안 연결(TLS, 약 0.7초)을 맺어 둔다.
//  - 녹음은 메인 loop(코어 1)가 하므로, 연결은 다른 코어(0)의 작은 태스크가 한다. 녹음이 끊기지 않는다.
//  - 보낼 때 맺어 둔 연결이 있으면 그것을 쓰고, 없거나 끊겼으면 예전처럼 새로 연결한다.
// ============================================================
#define PRECONNECT_MAX_AGE_MS 20000 // 이보다 오래된 연결은 서버가 끊었을 수 있어 버린다
#define RESPONSE_TIMEOUT_MS 12000   // Gemini 응답을 기다리는 최대 시간 (지나면 다시 보낸다)
NetworkClientSecure *chatPreTls = nullptr;
volatile int chatPreState = 0; // 0 없음, 1 연결 중, 2 준비됨, 3 실패
unsigned long chatPreAt = 0;    // 연결이 준비된 시각
unsigned long chatPreMs = 0;    // 연결에 걸린 시간

void chatPreTask(void *) {
  NetworkClientSecure *c = new NetworkClientSecure;
  c->setInsecure();
  unsigned long t = millis();
  if (c->connect(GEMINI_HOST, 443)) {
    chatPreMs = millis() - t;
    chatPreAt = millis();
    chatPreTls = c;
    chatPreState = 2;
  } else {
    delete c;
    chatPreState = 3;
  }
  vTaskDelete(nullptr);
}

// 맺어 둔 연결을 버린다 (연결 중이면 태스크가 끝난 뒤 다음 차례에 버려진다)
void chatPreDrop() {
  if (chatPreState == 1)
    return;
  if (chatPreTls) {
    chatPreTls->stop();
    delete chatPreTls;
    chatPreTls = nullptr;
  }
  chatPreState = 0;
}

// 녹음이 시작되면 부른다
void chatPreconnect() {
  if (chatPreState == 1)
    return; // 이미 연결 중
  if (chatPreState == 2 && chatPreTls && millis() - chatPreAt < PRECONNECT_MAX_AGE_MS && chatPreTls->connected())
    return; // 쓸 수 있는 연결이 이미 있다
  chatPreDrop();
  chatPreState = 1;
  if (xTaskCreatePinnedToCore(chatPreTask, "chatPre", 10240, nullptr, 1, nullptr, 0) != pdPASS)
    chatPreState = 3;
}

// 보낼 때 부른다: 맺어 둔 연결을 넘겨받는다. 아직 연결 중이면 최대 waitMs 기다린다. 없으면 nullptr.
NetworkClientSecure *chatTakePre(unsigned long waitMs) {
  unsigned long t = millis();
  while (chatPreState == 1 && millis() - t < waitMs)
    delay(5);
  if (chatPreState == 2 && chatPreTls && millis() - chatPreAt < PRECONNECT_MAX_AGE_MS && chatPreTls->connected()) {
    NetworkClientSecure *c = chatPreTls;
    chatPreTls = nullptr;
    chatPreState = 0;
    return c;
  }
  chatPreDrop();
  return nullptr;
}

// ============================================================
// HTTPS POST 헬퍼 - 요청 전송 & 응답 본문 반환
// ============================================================
String chatHttpsPost(const String &path, const String &bodyHead,
                     const char *bodyMid, size_t midLen,
                     const String &bodyTail) {
  unsigned long tStart = millis(); // 단계별 시간 재기 (A2): 연결 / 올리기 / 서버 생각 / 받기
  NetworkClientSecure *tls = chatTakePre(3000); // 말하는 동안 맺어 둔 연결 (없으면 nullptr)
  bool pre = tls != nullptr;
  if (!tls) {
    tls = new NetworkClientSecure;
    tls->setInsecure();
    if (!tls->connect(GEMINI_HOST, 443)) {
      Serial.println("[오류] Gemini 서버 연결 실패");
      delete tls;
      return "";
    }
  }
  unsigned long tConnected = millis();
  if (pre)
    Serial.printf("[시간] 미리 맺어 둔 연결을 씀 (연결에 %lu ms 걸렸던 것, 기다림 %lu ms)\n", chatPreMs, tConnected - tStart);

  uint32_t totalLen = bodyHead.length() + midLen + bodyTail.length();

  tls->printf("POST %s HTTP/1.0\r\n", path.c_str());
  tls->printf("Host: %s\r\n", GEMINI_HOST);
  tls->println("Content-Type: application/json");
  tls->printf("Content-Length: %d\r\n\r\n", totalLen);

  tls->print(bodyHead);
  if (bodyMid && midLen > 0) {
    for (size_t i = 0; i < midLen; i += 1024) {
      size_t chunk = min((size_t)1024, midLen - i);
      tls->write((const uint8_t *)bodyMid + i, chunk);
    }
  }
  tls->print(bodyTail);
  unsigned long tSent = millis();

  // 응답 수신
  String response = "";
  unsigned long t = millis();
  unsigned long tFirst = 0; // 첫 바이트가 온 시각 (= 서버가 생각을 마친 시각)
  while (millis() - t < RESPONSE_TIMEOUT_MS) {
    if (!tFirst && tls->available())
      tFirst = millis();
    while (tls->available())
      response += (char)tls->read();
    if (!tls->connected() && !tls->available())
      break;
    delay(1);
  }
  tls->stop();
  delete tls; // 메모리 반환

  unsigned long tEnd = millis();
  unsigned long upMs = tSent - tConnected;
  Serial.printf("[시간] 연결 %lu ms | 올리기 %lu ms (%u KB, %u KB/s) | 서버 생각 %lu ms | 받기 %lu ms\n",
                tConnected - tStart, upMs, (unsigned)(totalLen / 1024),
                (unsigned)(upMs ? totalLen / upMs : 0), // 바이트/ms = KB/s 와 거의 같다
                tFirst ? tFirst - tSent : tEnd - tSent, tFirst ? tEnd - tFirst : 0);

  // HTTP 헤더 제거 → JSON 본문만 반환
  int bodyStart = response.indexOf("\r\n\r\n");
  return (bodyStart >= 0) ? response.substring(bodyStart + 4) : response;
}

// JSON 문자열에서 특정 키의 문자열 값 추출
String chatExtractJsonString(const String &json, const String &key) {
  int idx = json.indexOf("\"" + key + "\":");
  if (idx < 0)
    return "";
  int qs = json.indexOf("\"", idx + key.length() + 3);
  if (qs < 0)
    return "";
  qs++;
  String result = "";
  while (qs < (int)json.length()) {
    char c = json[qs];
    if (c == '\\' && qs + 1 < (int)json.length()) {
      char next = json[qs + 1];
      if (next == '"') {
        result += '"';
        qs += 2;
      } else if (next == '\\') {
        result += '\\';
        qs += 2;
      } else if (next == 'n') {
        result += '\n';
        qs += 2;
      } else if (next == 't') {
        result += '\t';
        qs += 2;
      } else {
        result += c;
        qs++;
      }
    } else if (c == '"') {
      break;
    } else {
      result += c;
      qs++;
    }
  }
  return result;
}

// ============================================================
// Gemini 호출 (재시도 포함). 성공하면 응답 본문, 실패하면 "[...]" 형태의 오류 문구를 반환한다.
//  failText: 일반 실패 시 돌려줄 문구 ([인식 실패] 또는 [응답 실패])
// ============================================================
String chatGeminiPost(const char *label, const String &path, const String &head,
                      const char *mid, size_t midLen, const String &tail,
                      const char *failText, bool &ok) {
  ok = false;
  for (int attempt = 1; attempt <= API_RETRY_COUNT; attempt++) {
    if (!chatWant)
      return failText; // 대화가 꺼졌으면 더 시도하지 않는다
    String body = chatHttpsPost(path, head, mid, midLen, tail);
    if (body.length() == 0) {
      if (attempt < API_RETRY_COUNT) {
        Serial.printf("[%s] 전송 실패. 재시도 (%d/%d)...\n", label, attempt, API_RETRY_COUNT);
        delay(API_RETRY_DELAY_MS);
        continue;
      }
      return failText;
    }

    if (body.indexOf("\"error\":") >= 0) {
      if (body.indexOf("\"code\": 404") >= 0 || body.indexOf("\"code\":404") >= 0 || body.indexOf("NOT_FOUND") >= 0) {
        // 모델이 없거나 이 키로 쓸 수 없다. 다시 해도 같으므로 바로 끝낸다.
        Serial.printf("[%s] 모델 %s 을(를) 쓸 수 없습니다(404). gm 명령으로 모델을 바꾸세요: %s\n",
                      label, chatModel.c_str(), body.substring(0, 300).c_str());
        return "[모델 없음]";
      }
      if (body.indexOf("RESOURCE_EXHAUSTED") >= 0 || body.indexOf("429") >= 0) {
        Serial.printf("[%s] 할당량 초과(429)\n", label);
        if (attempt < API_RETRY_COUNT) { delay(3000); continue; }
        return "[할당량 초과]";
      } else if (body.indexOf("UNAVAILABLE") >= 0 || body.indexOf("503") >= 0) {
        Serial.printf("[%s] 서버 과부하(503)\n", label);
        if (attempt < API_RETRY_COUNT) { delay(3000); continue; }
        return "[서버 과부하]";
      } else {
        Serial.printf("[%s] API 오류: %s\n", label, body.substring(0, 300).c_str());
        if (attempt < API_RETRY_COUNT) { delay(API_RETRY_DELAY_MS); continue; }
        return failText;
      }
    }

    // Gemini 는 대답을 여러 조각(parts)으로 나눠 보낼 때가 있다. 모든 "text" 를 이어 붙인다.
    // (첫 조각만 읽으면 "수학 문제도 저에게 맡" 처럼 대답이 중간에 잘린다)
    String text;
    for (int from = 0;;) {
      int k = body.indexOf("\"text\":", from);
      if (k < 0)
        break;
      text += chatExtractJsonString(body.substring(k), "text");
      from = k + 7;
    }
    if (text.length() == 0) {
      Serial.printf("[%s] 응답에 text 없음: %s\n", label, body.substring(0, 300).c_str());
      if (attempt < API_RETRY_COUNT) { delay(API_RETRY_DELAY_MS); continue; }
      return failText;
    }
    text.trim();
    ok = true;
    return text;
  }
  return failText;
}

// 이름표 뒤의 글을 다듬는다: 앞의 공백, 콜론(: ：), 별표(마크다운 **) 를 떼고, 별표는 모두 지운다.
String chatCleanLabel(String s) {
  s.replace("*", "");
  s.replace("：", ":");
  s.trim();
  while (s.startsWith(":")) {
    s.remove(0, 1);
    s.trim();
  }
  return s;
}

// ③ Gemini 한 번 부르기 - 음성 → 들은 말 + 대답 (다중 턴 대화)
//    예전에는 STT, LLM 을 따로 불러 서버를 두 번 오갔다. 지금은 한 번만 오간다.
//    Gemini 가 아래처럼 두 줄로 답한다:
//      들은말: 앞으로 가 줘
//      대답: 네, 앞으로 갈게요!
//    성공하면 heard 에 들은 말, 반환값은 대답. 알아듣지 못했으면 "[인식 실패]" 를 돌려준다.
String chatGeminiTalk(size_t b64Len, String &heard, bool &ok) {
  Serial.println("[AI] Gemini 전송 중 (듣기+대답)...");
  heard = "";
  String path = String("/v1beta/models/") + chatModel +
                ":generateContent?key=" + geminiKey;

  String head = "{"
                "\"system_instruction\":{"
                "\"parts\":[{\"text\":\"당신은 사람과 대화하는 Otto 로봇입니다. "
                "사용자는 한국어 음성으로 말합니다. 친절하고 유쾌한 한국어로 2~3문장 이내로 간략하게 대답하세요. "
                "반드시 두 줄로만 출력하세요. 첫 줄은 '들은말: ' 뒤에 사용자가 말한 내용을 그대로 받아 적고, "
                "둘째 줄은 '대답: ' 뒤에 당신의 대답을 쓰세요. "
                "'네', '응', '아니' 처럼 아주 짧은 말도 그대로 받아 적고 대답하세요. "
                "말소리가 없고 두드리는 소리, 손뼉, 물건 소리, 잡음뿐이면 '들은말: 없음' 한 줄만 출력하세요. "
                "사람 목소리가 조금이라도 들리면 '없음'을 쓰지 말고 들린 대로 받아 적으세요. "
                "말소리는 있는데 알아들을 수 없으면 '들은말:' 한 줄만 비워서 출력하세요.\"}]"
                "},"
                "\"contents\":[";
  for (int i = 0; i < chatHistoryCount; i++) {
    head += "{\"role\":\"user\",\"parts\":[{\"text\":\"";
    head += jsonEscape(chatHistory[i].user);
    head += "\"}]},";
    head += "{\"role\":\"model\",\"parts\":[{\"text\":\"";
    head += jsonEscape(chatHistory[i].assistant);
    head += "\"}]},";
  }
  head += "{\"role\":\"user\",\"parts\":["
          "{\"inline_data\":{\"mime_type\":\"audio/wav\",\"data\":\"";
  // 생각 시간을 꺼서 응답을 빠르게. Gemini 2.x 는 thinkingBudget 0, Gemini 3 이후는 thinkingLevel "minimal"
  String tail = String("\"}}]}],\"generationConfig\":{\"thinkingConfig\":") +
                (chatModel.startsWith("gemini-2") ? "{\"thinkingBudget\":0}" : "{\"thinkingLevel\":\"minimal\"}") +
                "}}";

  String text = chatGeminiPost("AI", path, head, b64Buf, b64Len, tail, "[인식 실패]", ok);
  if (!ok)
    return text;

  // "들은말: ..." / "대답: ..." 나누기.
  // Gemini 가 형식을 조금 다르게 쓸 때가 있다: "들은말 :", "**들은말:**", "들은말"(콜론 없이 글자만) 등.
  // 이름표 글자만 찾고, 뒤에 붙은 공백, 콜론, 별표는 건너뛴다.
  // 들은 말 안에 "대답"이 들어 있을 수 있으므로("대답해 줘"), 대답 이름표는 들은말 다음 줄에서 찾는다.
  int hi = text.indexOf("들은말");
  int nl = hi >= 0 ? text.indexOf('\n', hi) : -1;
  int ai = hi < 0 ? text.indexOf("대답") : (nl >= 0 ? text.indexOf("대답", nl) : text.indexOf("대답:", hi));
  String reply;
  if (hi < 0 && ai < 0) {
    reply = chatCleanLabel(text); // 이름표가 아예 없다: 받은 글 전체를 대답으로 읽는다
  } else {
    if (hi >= 0) {
      int he = nl >= 0 ? nl : (ai > hi ? ai : (int)text.length());
      heard = chatCleanLabel(text.substring(hi + strlen("들은말"), he));
    }
    if (ai >= 0)
      reply = chatCleanLabel(text.substring(ai + strlen("대답")));
    // 대답 이름표가 없거나("들은말"만 왔다) 들은 말이 비었으면 = 알아듣지 못했다
  }
  // "들은말: 없음" = 말이 아닌 소리(두드림, 손뼉 등). 아무 말 없이 다시 듣는다 (chatStep).
  String h = heard;
  h.replace("(", ""); h.replace(")", ""); h.replace(".", ""); h.trim();
  if (h == "없음") {
    Serial.println("[AI] 말이 아닌 소리로 판단: 대답하지 않고 다시 듣습니다.");
    heard = "";
    ok = false;
    return "[잡음]";
  }
  if (reply.length() == 0 || (hi >= 0 && heard.length() == 0)) {
    Serial.printf("[AI] 형식에 맞는 대답이 없어 인식 실패로 처리: \"%s\"\n", text.substring(0, 100).c_str());
    ok = false;
    return "[인식 실패]";
  }

  // 대화 기록 저장 (가득 차면 가장 오래된 것을 민다). 다음 대화에는 글자로만 보낸다.
  String userLog = heard.length() ? heard : String("(음성)");
  String modelLog = "들은말: " + userLog + "\n대답: " + reply; // 로봇 차례도 같은 두 줄 형식으로 남겨 형식을 지키게 한다
  if (chatHistoryCount < MAX_HISTORY) {
    chatHistory[chatHistoryCount].user = userLog;
    chatHistory[chatHistoryCount].assistant = modelLog;
    chatHistoryCount++;
  } else {
    for (int i = 0; i < MAX_HISTORY - 1; i++)
      chatHistory[i] = chatHistory[i + 1];
    chatHistory[MAX_HISTORY - 1].user = userLog;
    chatHistory[MAX_HISTORY - 1].assistant = modelLog;
  }
  return reply;
}

// ============================================================
// URL 인코딩 (TTS용)
// ============================================================
String chatUrlEncode(const String &text) {
  String encoded = "";
  const char *src = text.c_str();
  while (*src) {
    uint8_t c = (uint8_t)*src;
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      encoded += (char)c;
    } else {
      char hex[4];
      sprintf(hex, "%%%02X", c);
      encoded += hex;
    }
    src++;
  }
  return encoded;
}

// ⑤ TTS 재생 시작 (끝날 때까지 기다리지 않는다)
void chatStartTTS(const String &text) {
  String ttsText = text;
  if (text == "[인식 실패]") {
    ttsText = "잘 들리지 않았습니다. 다시 말씀해 주세요.";
  } else if (text == "[할당량 초과]") {
    ttsText = "API 사용량이 초과되었습니다. 잠시 후에 다시 대화해 주세요.";
  } else if (text == "[서버 과부하]") {
    ttsText = "서버가 혼잡합니다. 잠시 후에 다시 시도해 주세요.";
  } else if (text == "[모델 없음]") {
    ttsText = "AI 모델을 쓸 수 없습니다. 프로그램의 모델 이름을 확인해 주세요.";
  } else if (text == "[응답 실패]") {
    ttsText = "죄송합니다. 오류가 발생하여 응답을 받을 수 없습니다.";
  }
  ttsText = utf8TruncateChars(ttsText, TTS_MAX_CHARS);

  // Google TTS (메모리를 아끼기 위해 http 사용)
  String url = "http://translate.google.com/translate_tts"
               "?ie=UTF-8&client=tw-ob&tl=ko&q=" +
               chatUrlEncode(ttsText);
  Serial.printf("[TTS] 음성 출력: \"%s\"\n", ttsText.c_str());
  chatAudio->connecttohost(url.c_str());
  chatState = CHAT_SPEAKING;
}

// ============================================================
// 대화 켜기 / 끄기
// ============================================================
// 마이크·스피커·버퍼를 준비하고 인사말로 시작한다. 실패하면 false 와 이유를 돌려준다.
// 마이크·스피커를 한 번만 초기화한다. (AI 대화와 라디오가 같이 쓴다)
// 마이크를 Audio 라이브러리보다 먼저 초기화해야 한다. 실패하면 false 와 이유를 돌려준다.
bool audioHwInit(const char *&err) {
  if (!psramFound()) {
    err = "no_psram"; // Tools → PSRAM → OPI PSRAM
    return false;
  }
  if (!chatHwReady) {
    setupMic();
    delay(200);
    chatAudio = new Audio();
    pinMode(SPK_SD, OUTPUT);
    digitalWrite(SPK_SD, HIGH); // 앰프 켜기
    delay(200);
    chatAudio->setPinout(SPK_BCLK, SPK_LRC, SPK_DOUT);
    chatAudio->setVolume(CHAT_VOLUME);
    chatHwReady = true;
    Serial.println("[OK] 마이크/스피커 초기화 완료");
  }
  return true;
}

// 생각 소리 "음~?" 를 만들어 SPIFFS 에 WAV 로 저장한다 (B2).
// 로봇이 콧노래처럼 "음~" 하고 끝을 살짝 올리는 소리: 150Hz 에서 210Hz 로 올라가는 낮은 음에
// 배음 6개를 섞고, 살짝 떨리게(비브라토) 한다. 0.55초, 16kHz 모노 16비트.
// 소리를 바꾸려면 THINK_SOUND_PATH 의 숫자를 올리고 아래 값을 바꾼다 (예전 파일은 지운다).
void chatMakeThinkSound() {
  if (SPIFFS.exists(THINK_SOUND_PATH))
    return;
  SPIFFS.remove("/think0.wav"); // 예전 이름 정리 (없으면 아무 일 없음)
  const int rate = SAMPLE_RATE;
  const int n = rate * 55 / 100; // 0.55초
  File f = SPIFFS.open(THINK_SOUND_PATH, FILE_WRITE);
  if (!f) {
    Serial.println("[생각 소리] 파일을 만들 수 없습니다 (SPIFFS)");
    return;
  }
  uint8_t hdr[44];
  writeWavHeader(hdr, n * 2);
  f.write(hdr, 44);

  int16_t buf[256];
  int k = 0;
  float phase = 0;
  const float attack = rate * 0.05f, release = rate * 0.18f;
  for (int i = 0; i < n; i++) {
    float t = (float)i / n;                                    // 0 ~ 1
    float f0 = 150.0f + 60.0f * t * t                          // 끝으로 갈수록 올라간다 ("음~?")
               + 3.0f * sinf(2 * PI * 6.0f * i / rate);         // 비브라토 6Hz
    phase += 2 * PI * f0 / rate;
    if (phase > 2 * PI * 1000) phase -= 2 * PI * 1000;
    float s = 0;
    static const float amp[6] = {1.0f, 0.55f, 0.35f, 0.18f, 0.10f, 0.06f}; // 배음: 콧소리처럼
    for (int h = 0; h < 6; h++)
      s += amp[h] * sinf(phase * (h + 1));
    float env = 1.0f;                                          // 부드럽게 시작하고 끝난다
    if (i < attack) env = sinf(PI / 2 * i / attack);
    else if (i > n - release) env = (n - i) / release;
    buf[k++] = (int16_t)(s / 2.24f * env * 0.55f * 32767);
    if (k == 256 || i == n - 1) {
      f.write((uint8_t *)buf, k * 2);
      k = 0;
    }
  }
  f.close();
  Serial.printf("[생각 소리] %s 를 만들었습니다 (%d KB)\n", THINK_SOUND_PATH, (n * 2 + 44) / 1024);
}

bool chatBegin(const char *&err) {
  if (geminiKey.isEmpty()) {
    err = "no_key"; // 웹의 [API 키]에서 Gemini API 키를 먼저 입력해야 한다
    return false;
  }
  if (!audioHwInit(err))
    return false;
  if (!wavBuf)
    wavBuf = (uint8_t *)ps_malloc(MAX_WAV_SIZE);
  if (!b64Buf)
    b64Buf = (char *)ps_malloc(MAX_B64_SIZE);
  if (!wavBuf || !b64Buf) {
    err = "no_mem";
    return false;
  }

  radioStopPlaying(true); // 라디오가 나오고 있으면 끈다 (스피커를 같이 쓴다)
  musicStop(true);        // 내 음악이 나오고 있으면 끈다
  speakStop(true);        // 말하기가 나오고 있으면 끈다
  digitalWrite(SPK_SD, HIGH);
  chatAudio->setVolume(CHAT_VOLUME);

  chatMakeThinkSound();   // 생각 소리 파일이 없으면 만든다 (처음 한 번, 약 13KB)
  otto.stop();            // 움직이던 동작은 멈춘다
  chatHistoryCount = 0;   // 새 대화
  chatOn = true;
  lightChatColor(false); // 대화 시작: 빨간색 (인사말이 끝나고 듣기 시작하면 녹색)
  chatStartTTS("안녕하세요! 저는 오토 로봇입니다. 녹색불이 켜지면 말씀하세요!");
  return true;
}

void chatEnd() {
  chatPreDrop();
  musicThinkStop();
  chatThinking = false;
  if (chatAudio)
    chatAudio->stopSong();
  digitalWrite(SPK_SD, LOW); // 앰프 끄기
  chatOn = false;
  lightChatEnd(); // LED 를 대화 전 상태로 되돌린다
  Serial.println("[AI 대화] 종료");
}

// 라디오를 켜려고 할 때 대화가 아직 끝나는 중이면 지금 바로 끝낸다.
// (끝나는 중에 라디오를 시작하면, 뒤늦게 실행되는 chatEnd() 가 라디오를 멈춰 버린다)
void chatForceStop() {
  chatWant = false;
  if (chatOn) {
    chatEnd();
    chatAck(false, true);
  }
}

// ============================================================
// 대화 한 단계 진행 (loop() 에서 계속 불린다)
// ============================================================
void chatStep() {
  chatAudio->loop(); // TTS 스트리밍은 항상 처리한다

  switch (chatState) {
  case CHAT_RECORDING: {
    size_t wavSize = chatRecordAudio();
    if (wavSize == 0)
      break; // 노이즈이거나 대화가 꺼짐 → 다시 대기 (꺼졌으면 chatLoop 가 정리한다)

    chatT0 = millis(); // 응답 시간 재기 시작 (말 끝을 알아챈 시각)
    size_t b64Len = chatEncodeBase64(wavSize);

    chatState = CHAT_THINKING;
    bool ok = false;
    String userText;
    String answer = chatGeminiTalk(b64Len, userText, ok);
    musicThinkStop();      // 생각 소리가 아직 나고 있으면 멈춘다 (아래에서 이 코어가 Audio 를 다시 쓴다)
    chatThinking = false;  // 보통 눈으로 돌아간다
    Serial.printf("[시간] AI 답 받음: %lu ms\n", millis() - chatT0);
    Serial.println("[사용자] " + userText);
    Serial.println("[AI 답변] " + answer);
    if (!chatWant)
      break;
    if (answer == "[잡음]") { // 말이 아닌 소리: "잘 들리지 않았습니다" 를 말하지 않고 바로 다시 듣는다
      chatState = CHAT_RECORDING;
      Serial.println("[AI 대화] 다음 질문을 말씀해 주세요...");
      break;
    }

    if (ok)
      chatPublishLog(userText, answer); // 웹 화면에 대화 기록을 보여준다
    chatTimeFirstSound = true;
    chatStartTTS(answer); // 인식 실패 등은 안내 음성만 들려주고 다시 듣는다
    break;
  }

  case CHAT_SPEAKING: {
    static unsigned long lastAudioChange = 0;
    static uint32_t lastAudioTime = 0;
    static bool tracking = false;

    if (!tracking) { // 방금 재생을 시작했다
      tracking = true;
      lastAudioTime = 0;
      lastAudioChange = millis();
    }

    uint32_t currTime = chatAudio->getAudioCurrentTime();
    if (currTime != lastAudioTime) {
      lastAudioTime = currTime;
      lastAudioChange = millis();
    }
    if (chatTimeFirstSound && currTime > 0) { // 첫 소리가 나왔다
      chatTimeFirstSound = false;
      Serial.printf("[시간] 말 끝 → 첫 소리: %lu ms\n", millis() - chatT0);
    }
    uint32_t timeoutLimit = (lastAudioTime == 0) ? 5000 : 2000;

    bool finished = !chatAudio->isRunning();
    bool stalled = !finished && (millis() - lastAudioChange > timeoutLimit);
    if (finished || stalled) {
      chatAudio->stopSong(); // 끝났어도 TTS 연결(TLS)을 닫아 내부 메모리를 돌려준다 (0.1.11)
      tracking = false;
      chatState = CHAT_RECORDING; // 바로 다음 질문을 듣는다
      Serial.println("[AI 대화] 다음 질문을 말씀해 주세요...");
    }
    break;
  }

  case CHAT_THINKING:
    // STT/LLM 은 동기 처리라서 이 상태로 돌아오지 않는다
    chatState = CHAT_RECORDING;
    break;
  }
}

// loop() 에서 호출한다. 요청된 상태(chatWant)와 실제 상태(chatOn)를 맞추고 대화를 진행한다.
void chatLoop() {
  // 부팅 후 Wi-Fi 가 연결되면 저장된 키를 한 번 확인한다 (대화 중에는 하지 않는다)
  if (chatKeyCheckPending && !chatOn && !chatWant && WiFi.status() == WL_CONNECTED && millis() > 8000) {
    chatKeyCheckPending = false;
    chatKeyCheck();
  }
  if (chatWant && !chatOn) {
    const char *err = nullptr;
    if (chatBegin(err)) {
      chatAck(true, true);
    } else {
      Serial.printf("[AI 대화] 시작 실패: %s\n", err);
      chatWant = false;
      chatAck(false, false, err);
    }
  } else if (!chatWant && chatOn) {
    chatEnd();
    chatAck(false, true);
  }

  if (chatOn)
    chatStep();
}

// ESP32-audioI2S 콜백
void audio_eof_mp3(const char *info) {
  Serial.println("[TTS] 스트림 재생 완료");
}
void audio_info(const char *info) { Serial.printf("[Audio] %s\n", info); }

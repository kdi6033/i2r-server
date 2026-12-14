# i2r 현장 서버 (local)

i2r-05 한 대를 **현장 서버(허브)** 로 만들어, 같은 공유기에 연결된 i2r-02/03/04 보드 여러 대를 한 홈페이지에서 보고 제어합니다.
인터넷이나 다른 서버는 필요 없습니다. i2r.link를 같은 공유기 안에서만 쓰는 작은 버전이라고 보면 됩니다.

```
 휴대폰·PC 브라우저 ──(웹)──▶ i2r-05 허브  http://i2r-hub.local
                               ① 홈페이지   ② 보드 관리   ③ MQTT 서버(1883)
                                              │  MQTT (i2r 프로토콜 pv 1, 그룹 local)
                        ┌─────────────┬───────┴─────┬─────────────┐
                     i2r-03        i2r-03        i2r-02        i2r-04 ...
```

| 버전 | 허브 `local-0.1.4`, 보드 `local-0.1.3` |
|---|---|
| 허브 | i2r-05 (ESP32-S3) 한 대 → 홈페이지 **http://i2r-hub.local** |
| 보드 | i2r-02, i2r-03, i2r-04 여러 대 (10대쯤, 허브 최대 16대) |
| 그룹 | `local` (토픽 `i2r/local/in`, `i2r/local/out`) |
| 바로 설치 | https://i2r.link/firmware 맨 아래 **i2r_server 펌웨어 → ② 현장 서버** |
| 펌웨어 파일 | https://github.com/kdi6033/download/tree/main/i2r_server/local |

## 바로 쓰기 (프로그램 없이)

준비물: i2r-05 한 대, i2r-02/03/04 한 대 이상, USB 케이블, PC의 크롬이나 엣지, 2.4GHz Wi-Fi

1. **서버 설치**: i2r-05를 USB로 PC에 연결하고 https://i2r.link/firmware 를 엽니다. 맨 아래 **② 현장 서버 → i2r-05**를 누르고, Wi-Fi 칸에 SSID와 PW를 넣은 뒤 **COM 포트 선택하고 펌웨어 설치 시작**을 누릅니다.
2. **PLC 설치**: i2r-02, i2r-03, i2r-04도 같은 방법으로 하나씩 설치합니다. **같은 Wi-Fi**를 넣습니다. 서버 주소는 넣지 않아도 PLC가 스스로 찾습니다.
3. **화면 열기**: 같은 Wi-Fi의 휴대폰이나 PC에서 **http://i2r-hub.local** 을 엽니다. 켜져 있는 PLC가 자동으로 등록되어 나타납니다.
   - 안 열리면 공유기 관리 화면에서 i2r-05의 IP를 찾아 `http://192.168.x.x`로 엽니다.
   - 휴대폰에서는 [PLC 앱](https://app.i2r.link/plc-app/)을 설치하고 **현장 서버**를 골라 두면 아이콘으로 바로 열립니다.

- **블루투스로 Wi-Fi 넣기** (local-0.1.3부터): Wi-Fi 정보가 없는 보드는 블루투스로 기다립니다. PLC는 `i2r-0X-XXXX`, 허브는 `i2r-hub-XXXX` 이름입니다. 펌웨어 화면의 **설정만 다시 보내기 (블루투스)**로 SSID와 PW만 보내면 됩니다. PLC는 허브 주소를 스스로 넣어 다시 붙습니다. (PC Chrome·Edge, 안드로이드 Chrome. 아이폰은 안 됨)
- **Wi-Fi 바꾸기, 초기화**: PLC는 **공장 초기화 버튼**, 허브는 **SW3**를 누릅니다. 누르는 동안 LED가 켜져 있고, 3초가 지나면 빠르게 깜박입니다. 손을 떼면 그때 지우고 다시 시작합니다.
  - 짧게: Wi-Fi만 지우고 블루투스 대기가 됩니다. 규칙과 등록한 PLC는 남습니다.
  - 3초 이상: PLC는 규칙, 스케줄, 센서 트리거, 보정까지, 허브는 등록한 PLC와 이름까지 지웁니다.
  - 블루투스로 기다리는 동안 PLC는 LED가 빠르게 깜박이고, 허브는 파랗게 빠르게 깜박입니다.
- **상태 LED**: 켜지면 계속 켜져 있다가, 연결되면 1초에 한 번 깜박입니다 (PLC는 허브 MQTT 접속, 허브는 Wi-Fi 연결과 MQTT 서버 시작). 허브는 빨간 불입니다 (local-0.1.4부터).
- 전체 설치는 보드에 저장된 Wi-Fi, 규칙, 스케줄을 모두 지웁니다. 이미 현장 서버로 쓰던 보드는 **앱만 설치**로 바꾸면 그대로 남습니다.
- 설치하기 전에 릴레이에 연결된 장치가 켜져도 괜찮은지 확인합니다.
- 프로그램을 고쳐서 쓰려면 아래 [소스로 설치하기](#소스로-설치하기-프로그램을-고칠-때)를 봅니다.

## 문서와 파일 안내

| 파일 | 설명 |
|---|---|
| [README.md](README.md) | 이 문서. 구성, 설치, 이름으로 찾기, 동작 방식, API, 도구, 주의 |
| [i2r-05/i2r-05.ino](i2r-05/i2r-05.ino) | **허브 펌웨어**. MQTT 서버(PicoMQTT, 1883), 웹 서버(80, 동시 8연결), 보드 목록 관리(연결됨/끊김, 상태 모으기), 홈페이지 명령을 보드 MQTT 명령으로 바꿔 보내고 답을 모아 돌려주기, 보드 자동 등록과 지우기, 보드 이름 저장(NVS), 시간 맞추기(`st`), mDNS `i2r-hub.local` 알리기. 파일 맨 위 주석에 설정과 구조 설명 |
| [i2r-05/page.h](i2r-05/page.h) | **홈페이지** (HTML, CSS, JS 한 파일). 보드 카드, 입력·출력 표시, 출력 스위치, 입력 규칙, 스케줄, 센서 트리거, 보정, 이름 바꾸기. `/api/state`를 1초마다 읽고 `/api/cmd`로 명령 |
| [i2r-05/logo.h](i2r-05/logo.h) | 홈페이지 로고 그림 (`/logo.png`) |
| [i2r-05/secrets.example.h](i2r-05/secrets.example.h) | Wi-Fi를 코드에 넣고 싶을 때 쓰는 예시. `secrets.h`로 복사해 씁니다 (`.gitignore`로 올라가지 않음). 보통은 USB로 넣으므로 필요 없습니다 |
| [i2r-03/i2r-03.ino](i2r-03/i2r-03.ino) | **보드 펌웨어** (i2r-03). I2R_PLC_IoT로 i2r 프로토콜(so, bio, sch, bs, gs, st) 처리, 규칙·스케줄 저장과 실행. 서버·그룹이 비어 있으면 `i2r-hub.local`, `local`을 넣음. 입력이 켜지고 꺼질 때 바로 상태를 보내고 시리얼에 `[입력] IN1 켜짐 → MQTT 보냄` 표시 |
| [i2r-02/i2r-02.ino](i2r-02/i2r-02.ino), [i2r-04/i2r-04.ino](i2r-04/i2r-04.ino) | i2r-02, i2r-04용. i2r-03과 `#define I2R_BOARD` 한 줄만 다릅니다 |
| [my_sketches/](my_sketches/README.md) | **내가 만든 프로그램**을 두는 곳. 예제 폴더를 여기에 복사해서 고칩니다 (git에 올라가지 않음) |
| `i2r-0X/ble.ino`, `i2r-05/ble.ino` | 블루투스로 Wi-Fi 받기 (Wi-Fi 정보가 없을 때만 켜짐). 네 폴더 똑같고 standalone 의 ble.ino 와도 같습니다 |
| [tools/mqtt-watch.py](tools/mqtt-watch.py) | **MQTT 메시지 보기**. 허브로 오가는 상태, 명령, 오류, 연결/끊김을 한국어 설명과 원래 JSON으로 보여 줌 (읽기만 함) |
| [tools/mqtt-watch.bat](tools/mqtt-watch.bat) | 두 번 눌러 `mqtt-watch.py --gs` 실행 (Windows) |
| [../protocol.md](../protocol.md) | 허브와 보드가 주고받는 i2r 프로토콜 원본 (토픽, 명령, 오류) |
| [../standalone/](../standalone/) | 보드 혼자 동작하는 방식. 홈페이지 화면은 이 화면을 그대로 가져와 여러 보드용으로 늘린 것 |
| [../sim/](../sim/) | 시뮬레이터. 가상 보드를 허브에 붙여 보드 없이 시험 (`setup-board.ps1`로 Wi-Fi 넣기도 여기) |

## 홈페이지에서 하는 것 (standalone 화면과 같음)

| 누르는 곳 | 하는 일 |
|---|---|
| 맨 위 보드 카드 | 제어할 보드 고르기 (초록 점 = 연결됨, 작은 점 = 입력·출력 상태) |
| 출력 스위치 | 출력 켜기/끄기 |
| 입력 이름 | 입력 규칙: 입력이 켜질 때/꺼질 때 → 지연 뒤 출력 바꾸기, 동작 시간 뒤 끄기 |
| 출력 이름 | 스케줄: 매일/매주(요일) 시작~종료 시간에 켜기, 시간대, 동기화 |
| 온도·습도 카드 (i2r-03) | 센서 트리거(올라갈 때/내려갈 때 출력 바꾸기), 보정 |
| ⚙ | 보드 이름, 입력·출력 이름 바꾸기 |
| 기기 지우기 | 더 쓰지 않는 보드를 목록에서 지우기 |

standalone에 없는 것:
- **자동 등록**: 새 보드가 허브에 접속하면 저절로 등록되고 저장됩니다. 허브를 껐다 켜도 목록에 남고, 꺼진 보드는 "끊김"으로 보입니다. 16대가 차면 새 보드가 가장 오래 소식이 없던 끊긴 보드 자리를 씁니다. 시뮬레이터의 가상 보드는 저장하지 않습니다.
- **기기 지우기**: 더 쓰지 않는 보드를 목록에서 지웁니다. 지운 보드를 껐다 켜거나 허브를 다시 켜서 새로 접속하면 자동으로 다시 등록되고 이름도 돌아옵니다. 보드 안의 규칙과 스케줄은 지우지 않으므로, 켜져 있으면 계속 동작합니다.

standalone과 다른 점: 출력의 "⏱ 남은 시간" 표시는 없습니다 (보드가 프로토콜로 보내지 않음).

## 소스로 설치하기 (프로그램을 고칠 때)

저장소를 받은 뒤 `local/` 폴더에서 합니다. 고친 프로그램은 예제 폴더 대신 `my_sketches/`에 복사해서 만듭니다. 아두이노 IDE를 쓰면 보드 폴더의 `.ino`를 열고 [파일 맨 위 설명](i2r-05/i2r-05.ino)의 보드 설정을 맞춥니다. COM 번호는 내 PC에 맞게 바꿉니다.

### 1. 컴파일과 업로드

라이브러리: **I2R_PLC 1.1.0 이상**, **I2R_IoT 0.3.0 이상**, PubSubClient, ArduinoJson 7, **PicoMQTT** (허브만)

```
arduino-cli lib install "I2R_PLC@1.1.1" PicoMQTT ArduinoJson PubSubClient I2R_IoT

# 허브 (i2r-05)
arduino-cli compile --fqbn esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,UploadSpeed=115200 i2r-05
arduino-cli upload  -p COM13 --fqbn esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,UploadSpeed=115200 i2r-05

# 보드 (i2r-03. i2r-02, i2r-04도 같은 설정)
arduino-cli compile --fqbn esp32:esp32:esp32:FlashSize=8M,PartitionScheme=huge_app i2r-03
arduino-cli upload  -p COM3 --fqbn esp32:esp32:esp32:FlashSize=8M,PartitionScheme=huge_app i2r-03
```

업로드 전에 릴레이에 연결된 장치가 켜져도 괜찮은지 확인합니다. 저장된 스케줄이 켜자마자 출력을 켤 수 있습니다.

### 2. Wi-Fi 넣기 (USB)

i2r-server 저장소의 `sim/setup-board.ps1`이 PC의 Wi-Fi 정보로 보냅니다. PC가 유선 연결이면 입력 창이 뜹니다. 비밀번호는 USB로 보드에만 들어가고 파일에 남지 않습니다.

```
# 허브: Wi-Fi만
powershell -ExecutionPolicy Bypass -File i2r-server/sim/setup-board.ps1 -Port COM13 -NoMqtt
# 보드: Wi-Fi + 허브 이름 + 그룹
powershell -ExecutionPolicy Bypass -File i2r-server/sim/setup-board.ps1 -Port COM3 -Broker i2r-hub.local -MqttPort 1883 -Group local
```

보드는 서버나 그룹 칸이 비어 있으면 `i2r-hub.local`, `local`을 스스로 넣습니다. 그래서 https://i2r.link/firmware 화면에서 Wi-Fi 이름과 비밀번호만 보내도 됩니다.

### 3. 홈페이지 열기

허브와 **같은 공유기**에 연결된 휴대폰이나 PC에서 **http://i2r-hub.local** 을 엽니다.
안 열리면(일부 안드로이드) 허브 시리얼에 나온 `http://192.168.x.x` 주소로 엽니다.

## 이름으로 찾기 (IP를 정하지 않음)

허브는 mDNS로 `i2r-hub.local` 이름을 알립니다. 보드는 MQTT 서버 주소로 이 이름을 저장해 두고, 접속할 때마다 이름으로 허브의 IP를 찾습니다.
그래서 공유기(ipTIME 등)에서 고정 IP나 DNS를 설정하지 않아도 되고, 허브가 다른 IP를 받아도 보드가 다시 찾아 붙습니다.

- 같은 공유기에 허브를 두 대 두려면 한 대의 `HOST_NAME`(i2r-05.ino)과 그 허브에 붙는 보드의 `HUB_HOST`를 함께 바꿉니다 (예: `i2r-hub2`).
- 그룹(`local`)도 허브의 `GROUP`과 보드의 `HUB_GROUP`이 같아야 합니다.

## 동작 방식

| 일 | 누가 |
|---|---|
| 입력 규칙, 스케줄, 센서 트리거 실행과 저장 | **각 보드** (I2R_PLC의 규칙 엔진). 허브가 꺼져도 계속 동작 |
| 다른 보드 출력 켜기 | 규칙이 있는 보드가 허브 MQTT 서버로 그 보드에 `so`를 보냄 (protocol.md 8장). 허브가 켜져 있어야 함 |
| 보드 이름, 입력·출력 이름 | 허브 (NVS, MAC별) |
| 등록한 보드 목록 | 허브 (NVS `hubboard`) |
| 시간 | 허브 → 보드: 보드가 접속하면 6초 뒤, 그리고 1시간마다 `st` |
| 연결됨/끊김 | 허브: MQTT 접속이 끊기면 바로, 소식이 150초 없으면 끊김 |
| 짧게 누른 입력 | 보드는 입력이 켜지고 꺼지는 순간 상태를 바로 보내고(평소 0.2초 묶음을 기다리지 않음), 허브는 켜진 입력을 화면에 최소 1.5초 보여 줌 |

브라우저는 MQTT를 쓰지 않고 허브와 HTTP로만 주고받습니다.

| 주소 | 내용 |
|---|---|
| `GET /api/state` | 허브 정보와 모든 보드 상태 (화면이 1초마다) |
| `POST /api/cmd` | standalone과 같은 명령 JSON + `"m"`(보드 MAC). 허브가 보드에 보내고 답을 모아 standalone 모양으로 돌려줌. 목록은 `{"items":[...]}` |

허브만 쓰는 오류 코드: `offline`(보드 끊김), `timeout`(보드가 3초 안에 답하지 않음), `no_board`(허브가 모르는 MAC).
허브만 쓰는 명령: `{"c":"remove","m":MAC}`(기기 지우기). 보드에는 보내지 않습니다.

## MQTT 메시지 보기 (`tools/`)

허브 MQTT 서버로 오가는 메시지(보드 상태, 명령, 오류, 연결/끊김)를 실시간으로 봅니다. 허브와 같은 Wi-Fi의 PC에서 실행합니다.

```
tools\mqtt-watch.bat                          (두 번 눌러 켜기. 시작할 때 모든 보드에 상태 요청)
python tools/mqtt-watch.py --host 192.168.0.10 --mac FF --log watch.txt
```

| 옵션 | 뜻 |
|---|---|
| `--host` | 허브 주소 (기본 `i2r-hub.local`. 이름을 못 찾으면 IP) |
| `--gs` | 시작할 때 모든 보드에 상태 요청 한 번 |
| `--mac FF` | MAC 끝이 FF인 보드 메시지만 |
| `--raw` | 설명 없이 원래 JSON만 |
| `--log 파일` | 파일에도 적기 |

필요한 것: Python, `python -m pip install "paho-mqtt>=2.0"`. 읽기만 하고 보드를 움직이는 명령은 보내지 않습니다.

## 시뮬레이터로 시험하기

i2r-server 시뮬레이터의 가상 보드를 허브에 붙이면 보드가 없어도 여러 대를 시험할 수 있습니다.

```
cd i2r-server/sim
python sim.py --server i2r-hub.local --group local --kind i2r-04 --boards 2 --no-web
```

## 주의

- MQTT 서버는 아이디 없이 접속을 받습니다. 공유기에서 1883 포트를 밖으로 열지 않습니다.
- 같은 공유기에 붙은 사람은 누구나 홈페이지로 릴레이를 켤 수 있습니다. 공용 Wi-Fi에서 쓰지 않습니다.
- 보드는 2.4GHz Wi-Fi만 됩니다.
- 허브가 다시 켜지면 보드가 다시 접속하는 데 몇 초에서 30초쯤 걸립니다 (이름 찾기 + MQTT 다시 접속 10초 간격).

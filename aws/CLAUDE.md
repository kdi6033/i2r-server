# aws/: Claude 작업 안내 (③ 내 아마존 서버)

> 🛠️ 만드는 중. 설치 스크립트 `install/install.sh`, 백엔드 `backend/i2r_backend.py`, 앱 `web/`(PWA)이 있습니다.

결정과 이유는 [../docs/architecture.md](../docs/architecture.md) 4장입니다. 바꾸기 전에 먼저 읽습니다.
사용자는 초보일 수 있습니다. 한국어로, 짧게, 다음에 무엇을 하면 되는지 알려 줍니다.

사용자는 보통 이렇게 말합니다.
- "AWS 서버 구축해 줘. IP는 …, 키는 …에 있어" → 1~3장을 `install/setup-server.ps1` 한 번으로 (서버, 앱, 백엔드, 계정 보관, 바깥 점검, 앱 링크까지). 보드가 꽂혀 있으면 이어서 4장 `install/connect-board.ps1`
  - IP나 .pem 위치를 말하지 않았으면 그 둘만 묻습니다 (영상을 아직 안 봤으면 `video-checklist.md`).
- "보드 연결했어" / "보드 꽂았어" / "연결했어 프로그램 다운로드 해 줘" / "보드 추가해 줘" → 4장. `aws/my_server/server.env`가 있으면 이렇게만 말해도 4장입니다. 말 자체가 동의이므로 따로 묻지 않고 진행합니다 (릴레이 안전만 묻기).
- "서버 점검해 줘" → 5장
- "이런 화면 만들어 줘" → 6장
- "내 아마존 서버에 AI 기능 추가해 줘" / "AWS AI 서버 구축해 줘" / "온도 AI 해 줘" → 7장 ([AI.md](AI.md))

## 0. 지킬 것

- **비밀 값을 채팅에 쓰지 않습니다.** .pem 내용, MQTT 비밀번호, 접속키, Wi-Fi 비밀번호를 출력하거나 옮겨 적지 않습니다. 스크립트가 파일에 바로 쓰고, Claude는 "저장됨"만 확인합니다.
- .pem은 **위치만** 받습니다. 채팅에 붙여 넣으면 쓰지 말고, 키를 새로 받으라고 안내합니다.
- 사용자에게 서버는 **고정 IP**로 안내합니다 (`https://<IP>`, Compass 연결 이름, MQTT 서버 칸). i2r.link 주소(test.i2r.link 등)는 쓰지 않습니다. 펌웨어를 받는 펌웨어 페이지만 예외입니다.
- 보드 설정(규칙, 스케줄, 센서 트리거, 보정, 알림 기준)은 보드에 저장합니다. 서버가 꺼져도 보드가 혼자 동작해야 합니다.
- 실제 IP, 계정, 그룹을 저장소 파일에 적거나 커밋하지 않습니다. 사용자 값은 `aws/my_server/`(git 제외)에만 둡니다.
- 서버를 지우는 일, 요금이 나오는 일은 먼저 묻습니다.

## 1. 접속 준비

1. IP와 .pem 위치를 확인합니다. 없으면 영상(`video-checklist.md`) 단계를 안내하고 멈춥니다.
2. Windows에서 .pem 권한이 너무 열려 있으면 ssh가 거부합니다. `icacls`로 사용자 본인만 읽게 고칩니다.
3. `ssh -i <pem> ubuntu@<IP>`로 접속해 봅니다.
   - 시간 초과: 영상의 포트 22, 고정 IP를 확인하게 합니다.
   - `Permission denied`: 다른 .pem이거나 사용자 이름이 다름. Ubuntu AMI는 `ubuntu`.
4. `lsb_release -a`로 Ubuntu 24.04인지, `free -m`으로 메모리를 봅니다.

## 2. 서버 설치

**한 번에 하기 (기본)**: 1~3장 전체를 스크립트 하나가 합니다. 4~6분 걸리니 timeout을 넉넉히(1200000) 주거나 백그라운드로 돌립니다.

```
powershell -NoProfile -ExecutionPolicy Bypass -File i2r-server/aws/install/setup-server.ps1 -Ip <IP> -Pem "<pem 위치>"
```
- 하는 일: .pem 권한(icacls) → SSH, Ubuntu 24.04·메모리 확인 → 꾸러미(`install/install.sh`, `install/status.sh`, `backend/`, `web/`)를 Windows tar로 묶어 scp로 `/tmp/i2r-pkg`에 올림 → CR 빼기, 문법 검사(`status.sh prep`) → 서버 안에서 백그라운드 설치 → 10초마다 `====` 단계 표시(최대 15분) → `결과|` 줄 → `server.env`를 `aws/my_server/`로 가져옴 → 바깥 점검(`install/check-server.py`: HTTPS 인증서 검증, 앱 401/200, 익명 MQTT 거절, 계정 주고받기) → `aws/my_server/app-link.txt` 만들고 PC 브라우저로 엶 (`-NoBrowser`면 안 엶).
- 끝 코드: 0 성공 / 10 .pem 없음 / 11 SSH 안 됨 / 12 Ubuntu 24.04 아님 / 13 꾸러미 올리기 실패 / 14 설치 실패·시간 초과(로그 끝을 봄) / 15 바깥 점검 실패.
- 출력에는 비밀 값이 없습니다. 끝 코드와 `통과|`/`실패|` 줄만 사용자에게 표로 알립니다.
- Git Bash의 `tar`는 `C:`를 원격 주소로 읽으므로 스크립트는 `C:\Windows\System32\tar.exe`를 씁니다.

손으로 할 때(스크립트가 안 될 때)의 순서는 아래와 같습니다. 다시 실행해도 안전합니다 (계정은 처음 한 번만 만듦).

```
# 1) 올리기 (aws 폴더에서)
tar -cf pkg.tar install/install.sh install/status.sh backend/i2r_backend.py web
scp -i <pem> pkg.tar ubuntu@<IP>:/tmp/i2r-pkg.tar
ssh -i <pem> ubuntu@<IP> 'rm -rf /tmp/i2r-pkg && mkdir -p /tmp/i2r-pkg && tar -C /tmp/i2r-pkg -xf /tmp/i2r-pkg.tar && bash /tmp/i2r-pkg/install/status.sh prep'
# 2) 실행은 따로 (SSH가 끊겨도 이어지게)
ssh -i <pem> ubuntu@<IP> 'sudo setsid nohup bash /tmp/i2r-pkg/install/install.sh <IP> >/dev/null 2>&1 < /dev/null & disown'
```
- 진행: `bash /tmp/i2r-pkg/install/status.sh step`(지금 단계), `done`(끝났으면 1), `result`(점검 결과 `결과|항목|결과` 줄). 로그는 `/var/log/i2r-install.log`. `pgrep -f i2r-install`은 확인 명령 자신이 잡히니 쓰지 않습니다.
- 로그에는 비밀 값이 찍히지 않습니다.

| 순서 | 내용 |
|---|---|
| 1 | 시간대 Asia/Seoul, 스왑 2GB (메모리 2GB 이하일 때) |
| 2 | Mosquitto: 익명 끔, 무작위 아이디(`i2r-xxxx`)·비밀번호(20자)·그룹, ACL `i2r/{그룹}/#`, 1883 |
| 3 | MongoDB: 127.0.0.1만, 캐시 제한 |
| 4 | Nginx + certbot(snap): IP 인증서 `--ip-address <IP> --preferred-profile shortlived`, deploy hook으로 Nginx 다시 읽기, `certbot renew --dry-run` 통과 확인 |
| 5 | 앱과 백엔드: `web/`을 `/var/www/i2r`에(빌드 없음, PWA), 백엔드를 `/opt/i2r/backend`에, systemd `i2r-backend`(사용자 i2r, 127.0.0.1:8081, 메모리 200MB 제한). Nginx가 `/api/`를 넘김(SSE 버퍼 끔). `server.env`는 root:i2r 640. 꾸러미가 없으면 임시 페이지 |
| 6 | 하루 한 번 MongoDB 백업, 매일 점검(인증서 남은 기간, IP, 디스크), unattended-upgrades (재시작 새벽 4시) |
| 7 | 점검: MQTT 로그인(맞는 계정 통과, 익명 거절), `https://<IP>` 응답, DB 저장, 타이머 켜짐 |

## 3. 계정 보관과 마무리

1. 서버의 계정 파일을 사용자 PC `aws/my_server/server.env`로 가져옵니다 (`SERVER`, `MQTT_PORT`, `MQTT_USER`, `MQTT_PASS`, `GROUP`, `ACCESS_KEY`). 화면에 찍지 않습니다.
   `ssh -i <pem> ubuntu@<IP> 'sudo cat /etc/i2r/server.env' > aws/my_server/server.env` 뒤에 항목 이름만 확인합니다.
   바깥에서 확인: `https://<IP>/`가 200(인증서 검증 포함), 익명 MQTT는 `Not authorized`, 계정으로는 자기 그룹 토픽 주고받기.
2. 사용자에게 알립니다.
   - "서버 설치가 끝났습니다."
   - 설치 링크 `https://<IP>/?k=<접속키>`는 **채팅에 쓰지 않고** `aws/my_server/app-link.txt`에 저장한 뒤 PC 브라우저로 엽니다 (PowerShell에서 `server.env`를 읽어 만들고 `Start-Process`). 휴대폰에는 사용자가 이 파일의 링크를 자기에게 보내 엽니다 (카카오톡 나에게 보내기 등). 한 번 열면 쿠키가 남아 다음부터는 `https://<IP>/`만으로 열립니다.
   - [앱 설치] 방법 (안드로이드 크롬 [설치] 또는 앱 오른쪽 위 [앱 설치], 아이폰 사파리 [공유] → [홈 화면에 추가])
   - "이제 보드를 USB로 꽂고 '보드 연결했어'라고 말해 주세요."
   - 설치 뒤에 할 수 있는 말 3~4줄 (README)
3. PC에 `server.env`가 없을 때(다른 PC 등)는 .pem으로 서버에서 다시 가져옵니다.

## 4. 보드 연결 ("보드 연결했어", "보드 추가해 줘")

사용자는 보드를 USB로 꽂고 한마디만 합니다. 나머지(펌웨어, Wi-Fi, 서버 계정, 등록 확인)는 모두 Claude가 합니다.

**한 번에 하기 (기본)**: 릴레이 안전을 묻고 "보드에 있던 프로그램은 지워집니다"를 알린 뒤 실행합니다. Wi-Fi 입력 창이 뜰 수 있으니 timeout을 넉넉히(600000) 줍니다.

```
powershell -NoProfile -ExecutionPolicy Bypass -File i2r-server/aws/install/connect-board.ps1 [-Port COM3] [-Board i2r-03]
```
- 하는 일: CH340 포트 찾기 → 배포용 bin(`kdi6033/download`의 `i2r_server/aws/<보드>.ino.merged.bin`, 없으면 관리자 PC 빌드 폴더) → esptool `write_flash 0x0`(921600, 안 되면 460800) → `sim/setup-board.ps1 -EnvFile aws/my_server/server.env` → `check-server.py --board`로 `gs` 답 확인(`보드|MAC|종류 버전 시각`).
- 끝 코드: 0 성공 / 20 server.env 없음 / 21 포트 없음 / 22 bin 없음 / 23 esptool 없음 / 24 쓰기 실패 / 25 Wi-Fi·서버 설정 실패 / 26 서버에서 답 없음(90초까지 기다림). 보드가 설정을 못 받으면 같은 설정을 두 번 더 보내고(Wi-Fi는 다시 묻지 않음), MQTT 접속이 늦으면(setup-board 끝 코드 4) 서버 확인으로 넘어가 기다립니다. 이미 펌웨어를 올렸으면 `-SkipFlash`.

아래는 스크립트가 하는 일을 단계로 적은 것입니다 (손으로 할 때, 문제를 찾을 때).
`server.env`가 없으면 서버를 아직 만들지 않은 것입니다. "AWS 서버를 먼저 만들까요, 시뮬레이터용으로 올릴까요?"라고 묻습니다 (시뮬레이터는 i2r-server CLAUDE.md 4.1장).

1. 포트와 보드 종류를 찾습니다 (i2r-server CLAUDE.md 4.1장 1~3번과 같음).
2. ③ aws 펌웨어를 올립니다. ③ 펌웨어는 i2r.link 공식 펌웨어에서 인증서만 뺀 것이라 i2r-03 화면과 똑같이 동작합니다 (architecture 4.4). ② 현장 서버처럼 **펌웨어 페이지와 같은 배포용 bin**(`kdi6033/download`의 `i2r_server/aws/i2r-0X.ino.merged.bin`)을 esptool로 `write-flash 0x0`으로 씁니다 (배포 전에는 관리자 PC의 `i2r/i2r_server/aws/i2r-0X/build/`). 사용자가 펌웨어 페이지 ③ 칸에서 이미 설치했으면 건너뜁니다. 보드에 있던 프로그램은 지워진다고 한 줄 알리고, 릴레이에 무엇이 연결되어 있는지 먼저 묻습니다. 사용자가 고친 펌웨어를 쓸 때만 소스로 컴파일합니다.
3. `setup-board.ps1 -Port COMx -EnvFile aws/my_server/server.env`로 `si`를 보냅니다: 서버, 1883, 아이디, 비밀번호, 그룹(`e`와 `g`) + PC의 Wi-Fi(못 읽으면 입력 창). timeout을 넉넉히(300000) 줍니다. 끝 코드 0이면 Wi-Fi와 내 서버 접속까지 된 것입니다.
   - 앱이 생기기 전에는 PC에서 `server.env` 계정으로 `i2r/<그룹>/#`을 구독하고 `i2r/<그룹>/in`에 `{"c":"gs"}`를 보내 답(`ver`, `time`)과 30초 하트비트를 확인합니다. 출력을 켜는 시험(`so`)은 릴레이가 비었다는 답을 받은 뒤에만 합니다.
4. 보드가 서버에 접속하면 백엔드가 그룹 토픽에서 새 MAC을 보고 **자동으로 등록**합니다 (② local과 같음). 사용자가 따로 추가하지 않습니다. 앱(백엔드) 보드 목록에 `online`으로 나오는지 확인합니다.
5. 사용자에게 Wi-Fi 이름, 앱에 보드가 자동으로 나타났다는 것을 알립니다. MAC은 대화에서만 씁니다.

Claude 없이 넣을 때는 앱 첫 화면의 [🔗 보드 연결 코드](`/api/connect-code`, `i2r-aws1.` + base64url JSON `s,p,u,w,g`)를 펌웨어 페이지 ③ 설치 창의 **연결 코드** 칸에 붙여 넣습니다 (USB 또는 블루투스). 등록은 어느 방법으로 넣어도 늘 자동입니다. 연결 코드는 비밀번호가 들어 있어 채팅에 쓰지 않습니다.

## 5. 서버 점검 ("서버 점검해 줘")

SSH로 들어가 확인하고, 문제가 있으면 고친 뒤 결과를 표로 보여 줍니다.

| 항목 | 확인 |
|---|---|
| 인증서 | 남은 기간, 갱신 타이머, 마지막 갱신 결과. 실패면 `certbot renew` 다시, 80 포트 확인 |
| IP | 서버 공인 IP가 `server.env`와 같은지. 다르면 고정 IP를 뗀 것 → 인증서 재발급, 보드 재설정 필요를 알림 |
| MQTT | 서비스 상태, 익명 거절, 붙어 있는 보드 수 |
| DB | 서비스 상태, 마지막 백업 시각 |
| 디스크, 메모리 | 80% 넘으면 오래된 로그, 백업 정리 |
| 보안 업데이트 | 마지막 실행, 재시작 필요 여부 |

## 6. 화면 바꾸기 ("이런 화면 만들어 줘")

- 앱은 빌드가 없는 파일 하나(`web/index.html`)입니다. 사용자 화면은 `aws/web/`을 `aws/my_server/web/`로 복사해서 고칩니다 (예제 `aws/web/`은 고치지 않음).
- 올리기: `tar -C aws/my_server -cf - web | ssh ... 'tar -C /tmp -xf - && sudo install -m 644 /tmp/web/* /var/www/i2r/'`. 서비스 워커는 네트워크를 먼저 쓰므로 앱을 다시 열면 바뀝니다.
- 백엔드를 고쳤으면 `/opt/i2r/backend/`에 올리고 `sudo systemctl restart i2r-backend`, `journalctl -u i2r-backend`로 확인합니다.
- 확인: 화면은 Edge를 `--headless=new --remote-debugging-port`로 켜고 CDP로 찍습니다 (SSE가 열려 있어 `--screenshot`만 쓰면 끝나지 않음).

## 7. AI 기능 추가 ("내 아마존 서버에 AI 기능 추가해 줘")

🛠️ 공통 틀과 온도 AI(`ai/`)는 가상 보드 시험까지 됐고, 서버 설치 스크립트와 앱 AI 탭은 아직 없습니다 (2027-01-02). 시험은 `python aws/ai/test_ai.py`. **[AI.md](AI.md)를 먼저 읽고 9장 순서대로** 합니다.
- 같은 서버에 덧붙입니다 (EC2를 더 만들지 않음). 펌웨어도 ③ 그대로입니다 (**고치지 않음**. 켜고 끄기는 서버의 `watch`가 `so`로, 켤 때는 늘 `d` 180초 이하. 보드에 `bs` 규칙을 넣지 않음, AI.md 6장).
- 서버가 없으면(`aws/my_server/server.env` 없음) 먼저 1~3장. "AWS AI 서버 구축해 줘"는 1~3장 뒤에 이어서 7장.
- 파일이 아직 없으면 만들기 전에 사용자 확인을 받고, AI.md 10장의 남은 결정을 한 번에 묻습니다.
- 첫날은 계산만 하고, 하루치가 쌓이면 다음 0시 5분부터 저절로 적용합니다 (끄기 스위치 있음).
- 새 제어(습도 등)는 `ai/jobs/temp.py`를 복사해 파일 하나로 만듭니다 (AI.md 2.1장). 안전 검사는 공통 틀에서만 고칩니다.

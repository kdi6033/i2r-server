#!/usr/bin/env bash
# i2r ③ 내 아마존 서버 설치 (Ubuntu 24.04)
# 사용: sudo bash install.sh <고정IP>
# 앱(web/)과 백엔드(backend/)는 /tmp/i2r-pkg 에 함께 올린 것을 설치합니다 (aws/CLAUDE.md 2장). 없으면 임시 페이지만 둡니다.
# 다시 실행해도 안전합니다. 계정(/etc/i2r/server.env)은 처음 한 번만 만들고 그다음에는 그대로 씁니다.
# 비밀 값(비밀번호, 접속키)은 화면과 로그에 찍지 않습니다.
set -euo pipefail

IP="${1:?고정 IP를 주세요: sudo bash install.sh 3.38.x.x}"
LOG=/var/log/i2r-install.log
exec >>"$LOG" 2>&1
export DEBIAN_FRONTEND=noninteractive
step() { echo; echo "==== [$(date '+%F %T')] $*"; }
WEB=/var/www/i2r
ENV=/etc/i2r/server.env
PKG=/tmp/i2r-pkg

step "0. 시작 (IP $IP)"

# ------------------------------------------------------------------
step "1. 시간대, 스왑"
timedatectl set-timezone Asia/Seoul
if ! swapon --show | grep -q .; then
  fallocate -l 2G /swapfile
  chmod 600 /swapfile
  mkswap /swapfile >/dev/null
  swapon /swapfile
  grep -q '^/swapfile' /etc/fstab || echo '/swapfile none swap sw 0 0' >> /etc/fstab
fi
swapon --show

# ------------------------------------------------------------------
step "2. 패키지"
apt-get update -q
apt-get install -y -q mosquitto mosquitto-clients nginx unattended-upgrades curl gnupg openssl snapd \
  python3-paho-mqtt python3-pymongo

# ------------------------------------------------------------------
step "3. 계정 (처음 한 번만 만듦)"
mkdir -p /etc/i2r
chmod 700 /etc/i2r
rnd() { local s; s=$(openssl rand -base64 64 | tr -dc 'A-Za-z0-9'); echo "${s:0:$1}"; }
hex() { local s; s=$(openssl rand -hex 16); echo "${s:0:$1}"; }
if [ ! -f "$ENV" ]; then
  cat > "$ENV" <<EOF
SERVER=$IP
MQTT_PORT=1883
MQTT_USER=i2r-$(hex 4)
MQTT_PASS=$(rnd 20)
GROUP=g-$(hex 6)
ACCESS_KEY=$(rnd 16)
EOF
  echo "새 계정을 만들었습니다."
else
  sed -i "s/^SERVER=.*/SERVER=$IP/" "$ENV"
  echo "이미 있는 계정을 씁니다."
fi
chmod 600 "$ENV"
# shellcheck disable=SC1090
. "$ENV"

# ------------------------------------------------------------------
step "4. Mosquitto (1883, 익명 끔, ACL)"
cat > /etc/mosquitto/conf.d/i2r.conf <<EOF
# i2r: 1883, 아이디와 비밀번호가 있어야 접속, 자기 그룹 토픽만
listener 1883 0.0.0.0
allow_anonymous false
password_file /etc/mosquitto/passwd
acl_file /etc/mosquitto/acl
EOF
rm -f /etc/mosquitto/passwd
touch /etc/mosquitto/passwd
chown mosquitto:mosquitto /etc/mosquitto/passwd
chmod 600 /etc/mosquitto/passwd
mosquitto_passwd -b /etc/mosquitto/passwd "$MQTT_USER" "$MQTT_PASS"
printf 'user %s\ntopic readwrite i2r/%s/#\n' "$MQTT_USER" "$GROUP" > /etc/mosquitto/acl
chown mosquitto:mosquitto /etc/mosquitto/acl
chmod 600 /etc/mosquitto/acl
systemctl enable mosquitto >/dev/null 2>&1
systemctl restart mosquitto
systemctl is-active mosquitto

# ------------------------------------------------------------------
step "5. MongoDB 8.0 (서버 안에서만, 캐시 제한)"
if ! command -v mongod >/dev/null; then
  curl -fsSL https://www.mongodb.org/static/pgp/server-8.0.asc | gpg --dearmor --yes -o /usr/share/keyrings/mongodb-server-8.0.gpg
  echo "deb [ arch=amd64,arm64 signed-by=/usr/share/keyrings/mongodb-server-8.0.gpg ] https://repo.mongodb.org/apt/ubuntu noble/mongodb-org/8.0 multiverse" \
    > /etc/apt/sources.list.d/mongodb-org-8.0.list
  apt-get update -q
  apt-get install -y -q mongodb-org
fi
cat > /etc/mongod.conf <<'EOF'
# i2r: 서버 안(127.0.0.1)에서만, 메모리 1GB 서버에서도 돌게 캐시 제한
storage:
  dbPath: /var/lib/mongodb
  wiredTiger:
    engineConfig:
      cacheSizeGB: 0.25
systemLog:
  destination: file
  logAppend: true
  path: /var/log/mongodb/mongod.log
net:
  port: 27017
  bindIp: 127.0.0.1
processManagement:
  timeZoneInfo: /usr/share/zoneinfo
EOF
systemctl enable mongod >/dev/null 2>&1
systemctl restart mongod
systemctl is-active mongod

# ------------------------------------------------------------------
step "6. Nginx, 임시 페이지"
mkdir -p "$WEB/.well-known/acme-challenge"
if [ ! -f "$WEB/index.html" ] || grep -q 'i2r-placeholder' "$WEB/index.html"; then
  cat > "$WEB/index.html" <<'EOF'
<!DOCTYPE html>
<html lang="ko"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>i2r 서버</title><!-- i2r-placeholder -->
<style>body{font-family:system-ui,sans-serif;max-width:32rem;margin:3rem auto;padding:0 1rem;line-height:1.6;color:#222}
h1{font-size:1.4rem}code{background:#f2f2f2;padding:.1rem .3rem;border-radius:4px}</style></head>
<body><h1>i2r 서버가 설치되었습니다</h1>
<p>MQTT, 데이터베이스, 보안 인증서가 준비되었습니다. 휴대폰 앱은 곧 이 자리에 들어옵니다.</p>
<p id="s"></p>
<script>fetch('status.json',{cache:'no-store'}).then(r=>r.json()).then(j=>{document.getElementById('s').textContent=
'점검 '+j.time+' · 인증서 '+j.cert_days+'일 남음 · 디스크 '+j.disk+'%'}).catch(()=>{})</script>
</body></html>
EOF
fi
write_nginx() {  # $1 = https 또는 http
  {
    echo 'server {'
    echo '  listen 80 default_server;'
    echo '  server_name _;'
    echo "  location /.well-known/acme-challenge/ { root $WEB; }"
    if [ "$1" = https ]; then
      echo '  location / { return 301 https://$host$request_uri; }'
      echo '}'
      echo 'server {'
      echo '  listen 443 ssl default_server;'
      echo '  server_name _;'
      echo '  ssl_certificate     /etc/letsencrypt/live/i2r-ip/fullchain.pem;'
      echo '  ssl_certificate_key /etc/letsencrypt/live/i2r-ip/privkey.pem;'
    fi
    echo "  root $WEB;"
    echo '  index index.html;'
    echo '  add_header X-Content-Type-Options nosniff always;'
    echo '  location = /status.json { add_header Cache-Control no-store; }'
    echo '  location /api/ {'
    echo '    proxy_pass http://127.0.0.1:8081;'
    echo '    proxy_http_version 1.1;'
    echo '    proxy_set_header Connection "";'
    echo '    proxy_buffering off;'
    echo '    proxy_read_timeout 3600s;'
    echo '  }'
    echo '  location / { try_files $uri $uri/ /index.html; add_header Cache-Control no-cache; }'
    echo '}'
  } > /etc/nginx/sites-available/i2r
  ln -sf /etc/nginx/sites-available/i2r /etc/nginx/sites-enabled/i2r
  rm -f /etc/nginx/sites-enabled/default
  nginx -t
  systemctl reload nginx || systemctl restart nginx
}
if [ -f /etc/letsencrypt/live/i2r-ip/fullchain.pem ]; then write_nginx https; else write_nginx http; fi

# ------------------------------------------------------------------
step "6b. 앱(웹, PWA)과 백엔드"
APP=0
if [ -f "$PKG/backend/i2r_backend.py" ] && [ -f "$PKG/web/index.html" ]; then
  id i2r >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin i2r
  chgrp i2r /etc/i2r "$ENV"; chmod 750 /etc/i2r; chmod 640 "$ENV"   # 백엔드(i2r 사용자)만 계정을 읽음
  install -d -m 755 /opt/i2r/backend
  install -m 644 "$PKG/backend/i2r_backend.py" /opt/i2r/backend/
  for f in index.html sw.js manifest.webmanifest icon-192.png icon-512.png; do install -m 644 "$PKG/web/$f" "$WEB/$f"; done
  cat > /etc/systemd/system/i2r-backend.service <<'UNIT'
[Unit]
Description=i2r backend (MQTT <-> MongoDB <-> app)
After=network-online.target mosquitto.service mongod.service
Wants=network-online.target

[Service]
User=i2r
Group=i2r
ExecStart=/usr/bin/python3 /opt/i2r/backend/i2r_backend.py
Restart=always
RestartSec=5
MemoryMax=200M
NoNewPrivileges=true
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
UNIT
  systemctl daemon-reload
  systemctl enable i2r-backend >/dev/null 2>&1
  systemctl restart i2r-backend
  APP=1
  echo "앱과 백엔드를 설치했습니다."
else
  echo "앱 꾸러미($PKG)가 없어 임시 페이지를 둡니다."
fi

# ------------------------------------------------------------------
step "7. Let's Encrypt IP 인증서 (자동 갱신)"
snap install core >/dev/null 2>&1 || true
snap list certbot >/dev/null 2>&1 || snap install --classic certbot
snap refresh certbot >/dev/null 2>&1 || true
ln -sf /snap/bin/certbot /usr/bin/certbot
certbot --version
mkdir -p /etc/letsencrypt/renewal-hooks/deploy
cat > /etc/letsencrypt/renewal-hooks/deploy/i2r-reload-nginx.sh <<'EOF'
#!/bin/sh
# 새 인증서를 받으면 nginx가 바로 다시 읽게 함
systemctl reload nginx
EOF
chmod +x /etc/letsencrypt/renewal-hooks/deploy/i2r-reload-nginx.sh
NEED_CERT=1
if [ -f /etc/letsencrypt/live/i2r-ip/cert.pem ] && \
   openssl x509 -in /etc/letsencrypt/live/i2r-ip/cert.pem -noout -text | grep -q "IP Address:$IP"; then
  NEED_CERT=0
fi
if [ "$NEED_CERT" = 1 ]; then
  certbot certonly -n --agree-tos --register-unsafely-without-email \
    --webroot -w "$WEB" --ip-address "$IP" --preferred-profile shortlived \
    --cert-name i2r-ip --force-renewal
fi
# 6일짜리 인증서: 3일 남으면 갱신 (certbot 타이머가 하루 두 번 검사)
RC=/etc/letsencrypt/renewal/i2r-ip.conf
if [ -f "$RC" ]; then
  if grep -q '^renew_before_expiry' "$RC"; then
    sed -i 's/^renew_before_expiry.*/renew_before_expiry = 3 days/' "$RC"
  else
    sed -i '1i renew_before_expiry = 3 days' "$RC"
  fi
  write_nginx https
fi

# ------------------------------------------------------------------
step "8. 백업, 매일 점검, 자동 보안 업데이트"
mkdir -p /var/backups/i2r
cat > /usr/local/bin/i2r-backup.sh <<'EOF'
#!/bin/sh
# MongoDB 하루 한 번 백업, 7일치만 남김
D=/var/backups/i2r/$(date +%F)
mongodump --quiet --out "$D"
find /var/backups/i2r -mindepth 1 -maxdepth 1 -type d -mtime +7 -exec rm -rf {} +
EOF
cat > /usr/local/bin/i2r-check.sh <<'EOF'
#!/bin/sh
# 매일 점검: 인증서 남은 기간, 공인 IP, 디스크 → status.json (앱이 읽어 경고를 띄움)
. /etc/i2r/server.env
C=/etc/letsencrypt/live/i2r-ip/cert.pem
days=-1
if [ -f "$C" ]; then
  end=$(date -d "$(openssl x509 -in "$C" -noout -enddate | cut -d= -f2)" +%s)
  days=$(( (end - $(date +%s)) / 86400 ))
  if [ "$days" -lt 2 ]; then certbot renew --cert-name i2r-ip -q || true
    end=$(date -d "$(openssl x509 -in "$C" -noout -enddate | cut -d= -f2)" +%s)
    days=$(( (end - $(date +%s)) / 86400 )); fi
fi
pub=$(curl -s -m 10 http://checkip.amazonaws.com || echo "")
ipok=false; [ "$pub" = "$SERVER" ] && ipok=true
disk=$(df --output=pcent / | tail -1 | tr -dc '0-9')
if [ "$disk" -gt 80 ]; then find /var/log -name '*.gz' -mtime +7 -delete; fi
printf '{"time":"%s","cert_days":%s,"ip_ok":%s,"disk":%s}\n' "$(date '+%F %H:%M')" "$days" "$ipok" "$disk" > /var/www/i2r/status.json
EOF
chmod +x /usr/local/bin/i2r-backup.sh /usr/local/bin/i2r-check.sh
cat > /etc/cron.d/i2r <<'EOF'
# i2r: 새벽 3시 30분 DB 백업, 5시 10분 점검
30 3 * * * root /usr/local/bin/i2r-backup.sh
10 5 * * * root /usr/local/bin/i2r-check.sh
EOF
cat > /etc/apt/apt.conf.d/20auto-upgrades <<'EOF'
APT::Periodic::Update-Package-Lists "1";
APT::Periodic::Unattended-Upgrade "1";
EOF
cat > /etc/apt/apt.conf.d/52i2r-upgrades <<'EOF'
Unattended-Upgrade::Automatic-Reboot "true";
Unattended-Upgrade::Automatic-Reboot-Time "04:00";
EOF
/usr/local/bin/i2r-check.sh

# ------------------------------------------------------------------
step "9. 점검"
ok() { echo "결과|$1|$2"; }
# MQTT: 익명은 거절, 계정은 통과
if timeout 5 mosquitto_pub -h 127.0.0.1 -t "i2r/$GROUP/out" -m x 2>/dev/null; then ok "MQTT 익명 거절" "실패(익명 접속됨)"; else ok "MQTT 익명 거절" "통과"; fi
( timeout 6 mosquitto_sub -h 127.0.0.1 -u "$MQTT_USER" -P "$MQTT_PASS" -t "i2r/$GROUP/out" -C 1 > /tmp/i2r_sub.txt 2>/dev/null ) &
sleep 1
mosquitto_pub -h 127.0.0.1 -u "$MQTT_USER" -P "$MQTT_PASS" -t "i2r/$GROUP/out" -m '{"test":1}' || true
wait || true
if grep -q '"test":1' /tmp/i2r_sub.txt 2>/dev/null; then ok "MQTT 계정 주고받기" "통과"; else ok "MQTT 계정 주고받기" "실패"; fi
rm -f /tmp/i2r_sub.txt
if timeout 5 mosquitto_pub -h 127.0.0.1 -u "$MQTT_USER" -P "$MQTT_PASS" -t "other/topic" -m x 2>/dev/null; then ok "MQTT ACL (다른 토픽)" "보내기는 되지만 브로커가 버림"; fi
if mongosh --quiet --eval 'db.runCommand({ping:1}).ok' 2>/dev/null | grep -q 1; then ok "MongoDB" "통과"; else ok "MongoDB" "실패"; fi
if [ -f /etc/letsencrypt/live/i2r-ip/fullchain.pem ]; then
  code=$(curl -s -o /dev/null -w '%{http_code}' -m 10 "https://$IP/" || echo 000)
  [ "$code" = 200 ] && ok "HTTPS (인증서 확인 포함)" "통과" || ok "HTTPS (인증서 확인 포함)" "실패($code)"
  if certbot renew --dry-run --no-random-sleep-on-renew --cert-name i2r-ip -q; then ok "인증서 갱신 시험" "통과"; else ok "인증서 갱신 시험" "실패"; fi
else
  ok "HTTPS" "실패(인증서 없음)"
fi
if [ "$APP" = 1 ]; then
  sleep 3
  systemctl is-active --quiet i2r-backend && ok "백엔드 서비스" "켜짐" || ok "백엔드 서비스" "꺼짐"
  c1=$(curl -s -o /dev/null -w '%{http_code}' -m 10 "https://$IP/api/me" || echo 000)
  c2=$(curl -s -o /dev/null -w '%{http_code}' -m 10 -H "Cookie: i2rk=$ACCESS_KEY" "https://$IP/api/me" || echo 000)
  [ "$c1" = 401 ] && ok "앱 접속키 없이 거절" "통과" || ok "앱 접속키 없이 거절" "실패($c1)"
  [ "$c2" = 200 ] && ok "앱 접속키로 접속" "통과" || ok "앱 접속키로 접속" "실패($c2)"
fi
systemctl is-active --quiet snap.certbot.renew.timer && ok "갱신 타이머" "켜짐" || ok "갱신 타이머" "꺼짐"
ok "자동 백업, 점검" "cron 등록"
ok "자동 보안 업데이트" "$(systemctl is-enabled unattended-upgrades 2>/dev/null || echo 확인필요)"
step "끝"
echo "I2R_INSTALL_DONE"

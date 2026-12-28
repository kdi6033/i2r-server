# i2r ③ 내 아마존 서버 한 번에 설치 (PC 에서 실행. Claude 가 "AWS 서버 구축해 줘"에서 부름)
#   powershell -NoProfile -ExecutionPolicy Bypass -File aws/install/setup-server.ps1 -Ip <고정IP> -Pem <키 파일.pem>
#
# 하는 일: .pem 권한 → SSH 접속, Ubuntu 24.04 확인 → 꾸러미(install.sh, backend, web) 올리기 → 서버 안에서 설치(백그라운드)
#          → 진행 보기 → 점검 결과 → 계정을 aws/my_server/server.env 로 → 바깥 점검 → 앱 설치 링크(app-link.txt) → 브라우저로 열기
# 다시 실행해도 안전합니다 (서버 계정은 처음 한 번만 만들고, 앱과 백엔드는 새것으로 바꿈).
# 비밀 값(.pem 내용, MQTT 비밀번호, 접속키)은 화면에 찍지 않습니다.
# 끝 코드: 0 성공 / 10 .pem 없음 / 11 SSH 접속 안 됨 / 12 Ubuntu 24.04 아님 / 13 올리기 실패 / 14 설치 실패·시간 초과 / 15 바깥 점검 실패
param(
  [Parameter(Mandatory = $true)][string]$Ip,
  [Parameter(Mandatory = $true)][string]$Pem,
  [switch]$NoBrowser
)
$ErrorActionPreference = "Continue"   # ssh 의 안내(stderr)를 오류로 보고 멈추지 않게. 실패는 끝 코드로 판단
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$aws = Split-Path $PSScriptRoot -Parent          # aws 폴더
$my = Join-Path $aws "my_server"
$envFile = Join-Path $my "server.env"
$Ip = $Ip.Trim()
if ($Ip -notmatch '^\d{1,3}(\.\d{1,3}){3}$') { Write-Host "고정 IP 모양이 아닙니다: $Ip"; exit 11 }

function Say([string]$t) { Write-Host "==== $t" }
$sshArgs = @("-i", $Pem, "-o", "StrictHostKeyChecking=accept-new", "-o", "ConnectTimeout=15", "-o", "BatchMode=yes", "-o", "ServerAliveInterval=20", "ubuntu@$Ip")
function Remote([string]$cmd) {
  $out = & ssh.exe @sshArgs $cmd 2>&1
  $script:rc = $LASTEXITCODE
  return $out
}

# ---------- 1. .pem ----------
Say "1. 키 파일 확인"
if (-not (Test-Path $Pem)) { Write-Host "키 파일이 없습니다: $Pem"; exit 10 }
$Pem = (Resolve-Path $Pem).Path
# Windows 에서 다른 사용자도 읽을 수 있으면 ssh 가 거부한다: 본인만 읽게
icacls $Pem /inheritance:r /grant:r "$($env:USERNAME):R" | Out-Null
$sshArgs[1] = $Pem

# ---------- 2. 접속 ----------
Say "2. 서버 접속 ($Ip)"
$info = Remote "grep -h VERSION_ID /etc/os-release; grep MemTotal /proc/meminfo; uname -m"
if ($rc -ne 0) {
  Write-Host ($info | Out-String)
  if (($info | Out-String) -match 'Permission denied') { Write-Host "키가 맞지 않습니다 (다른 .pem 이거나 사용자 이름이 ubuntu 가 아님)." }
  else { Write-Host "접속이 안 됩니다. 영상대로 고정 IP 연결, 보안 그룹의 22 포트를 확인하세요." }
  exit 11
}
$txt = $info | Out-String
if ($txt -notmatch 'VERSION_ID="24\.04"') { Write-Host "Ubuntu 24.04 가 아닙니다:"; Write-Host $txt; exit 12 }
$memMb = if ($txt -match 'MemTotal:\s+(\d+)') { [int]([long]$Matches[1] / 1024) } else { 0 }
Write-Host "Ubuntu 24.04, 메모리 ${memMb}MB"

# ---------- 3. 꾸러미 올리기 ----------
Say "3. 설치 꾸러미 올리기 (install.sh, backend, web)"
$tmp = Join-Path $env:TEMP "i2r-pkg-$PID.tar"
$tarExe = Join-Path $env:SystemRoot "System32\tar.exe"   # Git 의 tar 는 C: 를 원격 주소로 읽어서 Windows 기본 tar 를 씀
if (-not (Test-Path $tarExe)) { $tarExe = "tar.exe" }
& $tarExe -C $aws -cf $tmp install/install.sh install/status.sh backend/i2r_backend.py web
if ($LASTEXITCODE -ne 0) { Write-Host "꾸러미를 묶지 못했습니다."; exit 13 }
& scp.exe -i $Pem -o StrictHostKeyChecking=accept-new -o BatchMode=yes -q $tmp "ubuntu@${Ip}:/tmp/i2r-pkg.tar"
$scpRc = $LASTEXITCODE
Remove-Item $tmp -ErrorAction SilentlyContinue
if ($scpRc -ne 0) { Write-Host "서버로 올리지 못했습니다."; exit 13 }
$prep = Remote "rm -rf /tmp/i2r-pkg && mkdir -p /tmp/i2r-pkg && tar -C /tmp/i2r-pkg -xf /tmp/i2r-pkg.tar && rm /tmp/i2r-pkg.tar && bash /tmp/i2r-pkg/install/status.sh prep"
if (($prep | Out-String) -notmatch 'PREP_OK') { Write-Host ($prep | Out-String); exit 13 }

# ---------- 4. 설치 (서버 안에서 백그라운드. SSH 가 끊겨도 이어짐) ----------
Say "4. 설치 (3~5분)"
$before = [int]((Remote "bash /tmp/i2r-pkg/install/status.sh done") | Select-Object -Last 1)
$null = Remote "sudo setsid nohup bash /tmp/i2r-pkg/install/install.sh $Ip >/dev/null 2>&1 < /dev/null & disown"
$deadline = (Get-Date).AddMinutes(15); $lastStep = ""; $done = $false
while ((Get-Date) -lt $deadline) {
  Start-Sleep -Seconds 10
  $n = Remote "sudo bash /tmp/i2r-pkg/install/status.sh done"
  if ($rc -ne 0) { continue }   # 잠깐 끊김: 다시 본다
  $step = (Remote "sudo bash /tmp/i2r-pkg/install/status.sh step") | Select-Object -Last 1
  if ($step -and $step -ne $lastStep) { Write-Host "   $step"; $lastStep = $step }
  if ([int]($n | Select-Object -Last 1) -gt $before) { $done = $true; break }
}
if (-not $done) { Write-Host "15분 안에 끝나지 않았습니다. 서버의 /var/log/i2r-install.log 를 보세요."; exit 14 }

# ---------- 5. 서버 안 점검 결과 ----------
Say "5. 서버 안 점검"
$res = Remote "sudo bash /tmp/i2r-pkg/install/status.sh result"
$fail = 0
foreach ($l in $res) { if ($l -match '^결과\|(.+?)\|(.*)$') { Write-Host ("   {0}: {1}" -f $Matches[1], $Matches[2]); if ($Matches[2] -match '실패|꺼짐') { $fail++ } } }

# ---------- 6. 계정 보관 ----------
Say "6. 계정을 PC 에 보관 (aws/my_server/server.env, git 에 올라가지 않음)"
New-Item -ItemType Directory -Force $my | Out-Null
$envLines = Remote "sudo bash /tmp/i2r-pkg/install/status.sh env"
$keys = @($envLines | Where-Object { $_ -match '^[A-Z_]+=' })
if ($keys.Count -lt 6) { Write-Host "계정 파일을 받지 못했습니다."; exit 14 }
[System.IO.File]::WriteAllLines($envFile, [string[]]$keys)   # UTF-8 (BOM 없음)
Write-Host ("   저장됨: " + (($keys | ForEach-Object { ($_ -split '=')[0] }) -join ', '))

# ---------- 7. 바깥 점검 (PC 에서) ----------
Say "7. 바깥 점검 (PC 에서)"
$py = $null
foreach ($c in @("py", "python", "python3")) {
  try { $v = & $c -c "import paho.mqtt; print('ok')" 2>$null; if ($v -eq 'ok') { $py = $c; break } } catch {}
}
if (-not $py) {
  Write-Host "   paho-mqtt 가 있는 파이썬이 없어 바깥 MQTT 점검을 건너뜁니다 (python -m pip install `"paho-mqtt>=2.0`")."
} else {
  $chk = & $py (Join-Path $PSScriptRoot "check-server.py") $envFile
  foreach ($l in $chk) { $p = $l -split '\|'; if ($p.Count -ge 2) { Write-Host ("   {0}: {1} {2}" -f $p[1], $p[0], ($p[2..($p.Count - 1)] -join ' ')) } }
  if ($LASTEXITCODE -ne 0) { $fail++ }
}

# ---------- 8. 앱 설치 링크 ----------
Say "8. 앱 설치 링크"
$envv = @{}; foreach ($l in $keys) { $k, $v = $l -split '=', 2; $envv[$k] = $v }
$link = "https://$Ip/?k=$($envv.ACCESS_KEY)"; $envv = $null
$linkFile = Join-Path $my "app-link.txt"
[System.IO.File]::WriteAllLines($linkFile, [string[]]@("i2r 내 서버 앱 설치 링크 (접속키가 들어 있습니다. 남에게 보내지 마세요)", $link))
Write-Host "   저장됨: $linkFile (휴대폰에는 이 링크를 나에게 보내 여세요)"
if (-not $NoBrowser) { Start-Process $link; Write-Host "   PC 브라우저로 앱을 열었습니다." }
$link = $null

if ($fail -gt 0) { Write-Host "[확인 필요] 점검 실패 $fail 건"; exit 15 }
Write-Host "[성공] 서버 설치 끝: https://$Ip/  (MQTT ${Ip}:1883)"
exit 0

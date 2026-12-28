# i2r ③ 보드를 내 아마존 서버에 연결 (PC 에서 실행. Claude 가 "보드 연결했어"에서 부름)
#   powershell -NoProfile -ExecutionPolicy Bypass -File aws/install/connect-board.ps1 [-Port COM3] [-Board i2r-03] [-Bin <bin>] [-SkipFlash]
#
# 하는 일: 보드 포트(CH340) 찾기 → ③ aws 펌웨어 받기(펌웨어 페이지와 같은 bin) → esptool 로 쓰기(보드의 프로그램과 설정은 지워짐)
#          → sim/setup-board.ps1 -EnvFile 로 Wi-Fi + 서버 계정 넣기 → 서버에서 보드가 답하는지 확인
# 앱(백엔드)은 보드가 접속하면 저절로 등록합니다.
# 끝 코드: 0 성공 / 20 server.env 없음 / 21 포트 없음 / 22 펌웨어 없음 / 23 esptool 없음 / 24 쓰기 실패 / 25 Wi-Fi·계정 넣기 실패 / 26 서버에서 답 없음
param(
  [string]$Port = "",
  [ValidateSet("i2r-02", "i2r-03", "i2r-04")][string]$Board = "i2r-03",
  [string]$Bin = "",
  [switch]$SkipFlash
)
$ErrorActionPreference = "Continue"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$aws = Split-Path $PSScriptRoot -Parent
$repo = Split-Path $aws -Parent
$envFile = Join-Path $aws "my_server\server.env"
function Say([string]$t) { Write-Host "==== $t" }
if (-not (Test-Path $envFile)) { Write-Host "내 서버 계정($envFile)이 없습니다. 먼저 'AWS 서버 구축해 줘'로 서버를 만드세요."; exit 20 }

# ---------- 1. 포트 ----------
Say "1. 보드 포트"
if ($Port -eq "") {
  $devs = @(Get-PnpDevice -Class Ports -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -match 'CH340' })
  if ($devs.Count -gt 1) { Write-Host "CH340 포트가 여러 개입니다: $($devs.FriendlyName -join ', '). -Port 로 골라 주세요."; exit 21 }
  if ($devs.Count -eq 1 -and $devs[0].FriendlyName -match '\((COM\d+)\)') { $Port = $Matches[1] }
}
if ($Port -eq "") { Write-Host "보드(CH340)를 찾지 못했습니다. 데이터용 USB 케이블인지, CH340 드라이버가 있는지 확인하세요."; exit 21 }
Write-Host "   $Board, $Port"

if (-not $SkipFlash) {
  # ---------- 2. 펌웨어 ----------
  Say "2. ③ aws 펌웨어"
  if ($Bin -eq "") {
    $url = "https://raw.githubusercontent.com/kdi6033/download/main/i2r_server/aws/$Board.ino.merged.bin"
    $Bin = Join-Path $env:TEMP "i2r-aws-$Board.ino.merged.bin"
    try {
      [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
      Invoke-WebRequest -Uri $url -OutFile $Bin -UseBasicParsing
      Write-Host "   받음: 펌웨어 페이지와 같은 bin"
    } catch {
      # 아직 배포 전: 관리자 PC 의 빌드 결과
      $dev = "D:\homepage\i2r\i2r_server\aws\$Board\build\$Board.ino.merged.bin"
      if (Test-Path $dev) { $Bin = $dev; Write-Host "   배포 전이라 관리자 PC 의 빌드를 씁니다" }
      else { Write-Host "③ aws 펌웨어($Board)가 아직 펌웨어 페이지에 없습니다."; exit 22 }
    }
  }
  if (-not (Test-Path $Bin) -or (Get-Item $Bin).Length -lt 1000000) { Write-Host "펌웨어 파일이 이상합니다: $Bin"; exit 22 }

  # ---------- 3. esptool ----------
  $esptool = Get-ChildItem "$env:LOCALAPPDATA\Arduino15\packages\esp32\tools\esptool_py\*\esptool.exe" -ErrorAction SilentlyContinue |
    Sort-Object { [version]($_.Directory.Name -replace '[^\d.].*$', '') } -Descending | Select-Object -First 1
  $esp = @()
  if ($esptool) { $esp = @($esptool.FullName) }
  else {
    foreach ($c in @("py", "python", "python3")) {
      try { $v = & $c -m esptool version 2>$null; if ($LASTEXITCODE -eq 0) { $esp = @($c, "-m", "esptool"); break } } catch {}
    }
  }
  if ($esp.Count -eq 0) { Write-Host "esptool 이 없습니다: python -m pip install esptool"; exit 23 }

  # ---------- 4. 쓰기 ----------
  Say "4. 펌웨어 쓰기 (보드의 프로그램과 설정은 지워집니다, 약 40초)"
  $ok = $false
  foreach ($baud in @(921600, 460800)) {
    $cmdArgs = @()
    if ($esp.Count -gt 1) { $cmdArgs = $esp[1..($esp.Count - 1)] }
    $cmdArgs += @("--chip", "esp32", "--port", $Port, "--baud", "$baud", "write_flash", "0x0", $Bin)
    $out = & $esp[0] @cmdArgs 2>&1 | Out-String
    if ($LASTEXITCODE -eq 0 -and $out -match 'Hash of data verified|verified') { $ok = $true; break }
    Write-Host "   $baud 로 실패, 속도를 낮춰 다시"
  }
  if (-not $ok) {
    Write-Host ($out -split "`n" | Select-Object -Last 5 | Out-String)
    Write-Host "쓰지 못했습니다. 시리얼 모니터(Arduino IDE, 웹)를 닫고 다시 하세요."; exit 24
  }
  Write-Host "   쓰기, 검증 끝. 보드가 처음 켜지기를 기다립니다 (10초)"
  Start-Sleep -Seconds 10   # 새로 쓴 뒤 첫 부팅은 저장 공간을 만드느라 오래 걸려, 바로 보내면 설정을 못 받음
}

# ---------- 5. Wi-Fi + 서버 계정 ----------
Say "5. Wi-Fi 와 내 서버 계정 넣기 (입력 창이 뜨면 공유기 이름과 비밀번호)"
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $repo "sim\setup-board.ps1") -Port $Port -EnvFile $envFile
$sb = $LASTEXITCODE
if ($sb -eq 4) { Write-Host "   Wi-Fi는 연결됨. MQTT 접속은 보드가 다시 시도하는 중이라 서버에서 기다려 봅니다" }
elseif ($sb -ne 0) { Write-Host "Wi-Fi·계정 넣기 끝 코드 $sb (2 취소, 3 Wi-Fi 연결 안 됨: 비밀번호·2.4GHz 확인 뒤 다시)"; exit 25 }

# ---------- 6. 서버에서 확인 ----------
Say "6. 내 서버에서 보드 확인"
$py = $null
foreach ($c in @("py", "python", "python3")) {
  try { $v = & $c -c "import paho.mqtt; print('ok')" 2>$null; if ($v -eq 'ok') { $py = $c; break } } catch {}
}
if (-not $py) { Write-Host "   paho-mqtt 가 없어 확인을 건너뜁니다. 앱에서 보드가 보이는지 보세요."; exit 0 }
$chk = & $py (Join-Path $PSScriptRoot "check-server.py") $envFile --board
foreach ($l in $chk) { $p = $l -split '\|'; if ($p.Count -ge 2) { Write-Host ("   {0} {1} {2}" -f $p[0], $p[1], ($p[2..($p.Count - 1)] -join ' ')) } }
if ($LASTEXITCODE -ne 0) { exit 26 }
Write-Host "[성공] 보드가 내 서버에 붙었습니다. 앱에 저절로 나타납니다."
exit 0

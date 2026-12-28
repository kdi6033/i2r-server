# i2r 실제 보드(I2R_IoT 02_PLC_Simulator 등)에 Wi-Fi와 MQTT 설정(si)을 USB로 자동으로 넣는 스크립트
# Claude Code가 "연결했어 프로그램 다운로드 해줘"에서 업로드 뒤에 실행한다. 사람이 직접 실행해도 된다.
#   powershell -ExecutionPolicy Bypass -File setup-board.ps1 [-Port COM3] [-AskWifi]
#   내 아마존 서버(③ aws): -EnvFile aws/my_server/server.env  (서버, 포트, 아이디, 비밀번호, 그룹을 그 파일에서 읽음)
#
# - MQTT: 켜져 있는 시뮬레이터(http://localhost:8000~8003)의 서버, 포트, 그룹을 그대로 넣는다.
#         그래서 보드가 시뮬레이터 화면에 바로 나타난다. 시뮬레이터가 없으면 test.mosquitto.org, 그룹은 MAC.
# - Wi-Fi: 이 PC가 지금 연결된 Wi-Fi 이름과 Windows에 저장된 비밀번호를 읽어 보낸다.
#          못 읽으면(유선 연결, 회사 Wi-Fi 등) 또는 -AskWifi면 입력 창을 띄워 사용자가 직접 넣는다.
# - 비밀번호는 화면, 로그, 파일 어디에도 남기지 않는다 (Windows 내보내기 파일은 읽고 바로 지운다).
# 끝 코드: 0 성공(Wi-Fi와 MQTT 접속), 1 보내지 못함, 2 취소, 3 Wi-Fi 연결 안 됨, 4 MQTT 접속 안 됨
param(
  [string]$Port = "",
  [string]$Sim = "",          # 시뮬레이터 주소. 비우면 localhost:8000~8003을 찾는다
  [string]$Broker = "",       # 직접 정하기. 비우면 시뮬레이터를 따른다
  [int]$MqttPort = 0,
  [string]$Group = "",        # 직접 정하기. 비우면 시뮬레이터 그룹 (시뮬레이터가 없으면 MAC)
  [switch]$AskWifi,           # PC Wi-Fi를 쓰지 않고 입력 창으로 받기
  [switch]$NoMqtt,            # MQTT 없이 Wi-Fi만
  [string]$EnvFile = ""       # ③ aws server.env (SERVER, MQTT_PORT, MQTT_USER, MQTT_PASS, GROUP)
)
$ErrorActionPreference = "Stop"
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch {}

# ---------- 1. 보드 포트 ----------
if ($Port -eq "") {
  $dev = Get-PnpDevice -Class Ports -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -match 'CH340' }
  $devs = @($dev)
  if ($devs.Count -gt 1) { Write-Host "CH340 포트가 여러 개입니다. -Port COM번호 로 골라 주세요."; exit 1 }
  if ($devs.Count -eq 1 -and $devs[0].FriendlyName -match '\((COM\d+)\)') { $Port = $Matches[1] }
  if ($Port -eq "") { Write-Host "보드 포트(CH340)를 찾지 못했습니다. USB 케이블을 확인하세요."; exit 1 }
}
Write-Host "보드 포트: $Port"

# ---------- 2. MQTT 서버와 그룹 ----------
$mqttUser = ""; $mqttPass = ""
if ($EnvFile -ne "") {
  if (-not (Test-Path $EnvFile)) { Write-Host "$EnvFile 이 없습니다."; exit 1 }
  $envv = @{}
  foreach ($l in Get-Content $EnvFile) { if ($l -match '^\s*([A-Z_]+)\s*=\s*(.*?)\s*$') { $envv[$Matches[1]] = $Matches[2].Trim('"') } }
  foreach ($k in 'SERVER','MQTT_USER','MQTT_PASS','GROUP') { if (-not $envv[$k]) { Write-Host "$EnvFile 에 $k 가 없습니다."; exit 1 } }
  $Broker = $envv.SERVER; $Group = $envv.GROUP
  $MqttPort = if ($envv.MQTT_PORT) { [int]$envv.MQTT_PORT } else { 1883 }
  $mqttUser = $envv.MQTT_USER; $mqttPass = $envv.MQTT_PASS; $envv = $null
  Write-Host "MQTT: 내 서버 $Broker`:$MqttPort, 아이디 $mqttUser, 그룹 $Group (비밀번호는 보내기만 함)"
}
$simInfo = $null
if (-not $NoMqtt -and $Broker -eq "") {
  $urls = @()
  # localhost는 Windows PowerShell이 IPv6(::1)를 먼저 찾아 시간 초과가 나므로 127.0.0.1을 쓴다
  if ($Sim -ne "") { $urls += $Sim } else { foreach ($n in 8000..8003) { $urls += "http://127.0.0.1:$n" } }
  foreach ($u in $urls) {
    try {
      $r = Invoke-RestMethod -Uri "$u/api/boards" -TimeoutSec 2
      if ($r.server) { $simInfo = $r; $Sim = $u; break }
    } catch {}
  }
  if ($simInfo) {
    if ($simInfo.user) {
      Write-Host "시뮬레이터가 아이디가 있는 서버($($simInfo.server))를 씁니다. MQTT 비밀번호가 필요해 자동으로 넣을 수 없습니다."
      Write-Host "I2R_IoT의 tools/send-si.ps1을 직접 실행하세요."
      exit 1
    }
    $Broker = $simInfo.server
    if ($MqttPort -eq 0) { $MqttPort = [int]$simInfo.port }
    if ($Group -eq "") { $Group = $simInfo.group }
    Write-Host "MQTT: 시뮬레이터($Sim)와 같게 $Broker`:$MqttPort, 그룹 $Group"
  } else {
    $Broker = "test.mosquitto.org"
    Write-Host "MQTT: 켜진 시뮬레이터가 없어 기본 서버 $Broker, 그룹은 보드 MAC으로 정합니다."
  }
}
if ($MqttPort -eq 0) { $MqttPort = 1883 }

# ---------- 3. Wi-Fi ----------
function Get-PcWifi {
  # 지금 연결된 Wi-Fi의 이름, 채널, 저장된 비밀번호. 못 읽으면 why에 까닭
  $res = @{ ssid = ""; pw = $null; ch = 0; why = "" }
  $info = $null
  try { $info = & netsh wlan show interfaces 2>$null } catch {}
  if (-not $info) { $res.why = "이 PC에 Wi-Fi가 없거나 꺼져 있습니다"; return $res }
  $prof = ""
  foreach ($l in $info) {
    if ($l -match '^\s*SSID\s*:\s*(.+?)\s*$') { $res.ssid = $Matches[1] }
    elseif ($l -match '^\s*(Profile|프로필)\s*:\s*(.+?)\s*$') { $prof = $Matches[2] }
    elseif ($l -match '^\s*(Channel|채널)\s*:\s*(\d+)') { $res.ch = [int]$Matches[2] }
  }
  if ($res.ssid -eq "") { $res.why = "이 PC가 Wi-Fi에 연결되어 있지 않습니다 (유선 연결)"; return $res }
  if ($prof -eq "") { $prof = $res.ssid }
  $tmp = Join-Path ([IO.Path]::GetTempPath()) ("i2r-wifi-" + [guid]::NewGuid().ToString("N"))
  New-Item -ItemType Directory -Path $tmp | Out-Null
  try {
    & netsh wlan export profile "name=$prof" key=clear "folder=$tmp" 2>$null | Out-Null
    $f = Get-ChildItem $tmp -Filter *.xml | Select-Object -First 1
    if (-not $f) { $res.why = "Windows에서 Wi-Fi 정보를 읽지 못했습니다"; return $res }
    [xml]$x = [IO.File]::ReadAllText($f.FullName, [Text.Encoding]::UTF8)
    $n = $x.WLANProfile.SSIDConfig.SSID.name
    if ($n) { $res.ssid = $n }
    $sec = $x.WLANProfile.MSM.security
    $auth = "$($sec.authEncryption.authentication)"
    if ($auth -eq "open") { $res.pw = ""; return $res }
    if ($auth -notmatch 'PSK|SAE') { $res.why = "회사/학교용 Wi-Fi($auth)라 보드가 쓸 수 없거나 비밀번호를 읽을 수 없습니다"; return $res }
    $k = $sec.sharedKey
    if ($k -and "$($k.protected)" -eq "false" -and $k.keyMaterial) { $res.pw = "$($k.keyMaterial)" }
    else { $res.why = "Windows가 저장된 비밀번호를 보여 주지 않습니다" }
    return $res
  } finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
  }
}

function Show-WifiForm([string]$ssid, [string]$why) {
  Add-Type -AssemblyName System.Windows.Forms
  Add-Type -AssemblyName System.Drawing
  $f = New-Object Windows.Forms.Form
  $f.Text = "i2r 보드 Wi-Fi 설정"
  $f.Size = New-Object Drawing.Size(420, 250)
  $f.StartPosition = "CenterScreen"; $f.TopMost = $true
  $f.FormBorderStyle = "FixedDialog"; $f.MaximizeBox = $false; $f.MinimizeBox = $false
  $msg = New-Object Windows.Forms.Label
  $msg.Location = New-Object Drawing.Point(15, 10); $msg.Size = New-Object Drawing.Size(380, 45)
  $msg.Text = "보드가 쓸 공유기(2.4GHz)를 넣어 주세요.`n" + $why
  $l1 = New-Object Windows.Forms.Label; $l1.Text = "공유기 이름"; $l1.Location = New-Object Drawing.Point(15, 65); $l1.AutoSize = $true
  $t1 = New-Object Windows.Forms.TextBox; $t1.Location = New-Object Drawing.Point(110, 62); $t1.Width = 270; $t1.Text = $ssid
  $l2 = New-Object Windows.Forms.Label; $l2.Text = "비밀번호"; $l2.Location = New-Object Drawing.Point(15, 100); $l2.AutoSize = $true
  $t2 = New-Object Windows.Forms.TextBox; $t2.Location = New-Object Drawing.Point(110, 97); $t2.Width = 270; $t2.UseSystemPasswordChar = $true
  $note = New-Object Windows.Forms.Label
  $note.Location = New-Object Drawing.Point(15, 130); $note.Size = New-Object Drawing.Size(380, 20)
  $note.Text = "비밀번호는 USB로 보드에만 저장되고 어디에도 남지 않습니다."
  $ok = New-Object Windows.Forms.Button; $ok.Text = "보내기"; $ok.Location = New-Object Drawing.Point(210, 165); $ok.DialogResult = "OK"
  $cancel = New-Object Windows.Forms.Button; $cancel.Text = "취소"; $cancel.Location = New-Object Drawing.Point(300, 165); $cancel.DialogResult = "Cancel"
  $f.AcceptButton = $ok; $f.CancelButton = $cancel
  $f.Controls.AddRange(@($msg, $l1, $t1, $l2, $t2, $note, $ok, $cancel))
  $f.Add_Shown({ $f.Activate(); if ($t1.Text -eq "") { $t1.Focus() } else { $t2.Focus() } })
  $r = $f.ShowDialog()
  $out = $null
  if ($r -eq "OK" -and $t1.Text.Trim() -ne "") { $out = @{ ssid = $t1.Text.Trim(); pw = $t2.Text } }
  $f.Dispose()
  return $out
}

$wifi = $null
$pc = @{ ssid = ""; pw = $null; ch = 0; why = "직접 넣기를 골랐습니다" }
if (-not $AskWifi) { $pc = Get-PcWifi }
if ($null -ne $pc.pw) {
  $wifi = @{ ssid = $pc.ssid; pw = $pc.pw }
  Write-Host "Wi-Fi: 이 PC가 연결된 `"$($pc.ssid)`" (비밀번호는 Windows에 저장된 것을 씀)"
  if ($pc.ch -gt 14) {
    Write-Host "  주의: PC가 5GHz(채널 $($pc.ch))로 연결되어 있습니다. 보드는 2.4GHz만 됩니다. 공유기가 두 대역을 같은 이름으로 내보내면 괜찮습니다."
  }
} else {
  Write-Host "Wi-Fi: $($pc.why). 입력 창을 띄웁니다. 화면에서 공유기 이름과 비밀번호를 넣어 주세요."
  $wifi = Show-WifiForm $pc.ssid $pc.why
  if ($null -eq $wifi) { Write-Host "취소했습니다. 보드 설정은 바뀌지 않았습니다."; exit 2 }
  Write-Host "Wi-Fi: 입력 창에서 받은 `"$($wifi.ssid)`""
}

# ---------- 4. 보내기 ----------
$cfg = [ordered]@{ c = "si"; ssid = $wifi.ssid; password = $wifi.pw; mqttBroker = "" }
if (-not $NoMqtt) {
  $cfg.mqttBroker = $Broker
  $cfg.mqttPort = $MqttPort
  if ($Group -ne "") { $cfg.g = $Group }
  if ($mqttUser -ne "") { $cfg.mqttUser = $mqttUser; $cfg.mqttPass = $mqttPass }
  if ($EnvFile -ne "") { $cfg.e = $Group }   # ③ aws 펌웨어(i2r.link 기반)는 그룹을 e 칸에서 읽음
}
$line = $cfg | ConvertTo-Json -Compress
$secret = $wifi.pw
$cfg = $null; $wifi = $null; $pc = $null

function Hide-Secret([string]$s) {
  $s = $s -replace '"(password|mqttPass)"\s*:\s*"[^"]*"', '"$1":"***"'
  if ($secret) { $s = $s.Replace($secret, "***") }
  if ($mqttPass) { $s = $s.Replace($mqttPass, "***") }
  return $s
}

$p = New-Object System.IO.Ports.SerialPort $Port, 115200
$p.Encoding = [System.Text.Encoding]::UTF8
$p.NewLine = "`n"
$p.DtrEnable = $false   # 포트를 열 때 보드가 리셋되지 않게
$p.RtsEnable = $false
$code = 1
try {
  try { $p.Open() } catch { Write-Host "$Port 를 열 수 없습니다. 시리얼 모니터(Arduino IDE, i2r.link 웹)를 닫고 다시 하세요."; exit 1 }
  Start-Sleep -Milliseconds 500
  $null = $p.ReadExisting()
  $p.WriteLine($line)
  Write-Host "설정을 보냈습니다. 보드가 다시 시작하는 것을 30초까지 지켜봅니다..."
  $start = Get-Date; $end = $start.AddSeconds(30); $buf = ""
  $okSeen = $false; $wifiOk = $false; $mqttOk = $false
  $resend = @(5, 12); $ri = 0   # 보드가 막 켜지는 중이면 못 받으므로, 답이 없으면 같은 설정을 다시 보냄 (Wi-Fi는 다시 묻지 않음)
  while ((Get-Date) -lt $end) {
    $buf += $p.ReadExisting()
    if (-not $okSeen -and $ri -lt $resend.Count -and ((Get-Date) - $start).TotalSeconds -ge $resend[$ri]) {
      $ri++; $p.WriteLine($line); Write-Host "보드 답이 없어 설정을 다시 보냈습니다 ($ri)"
    }
    if (-not $okSeen -and $buf -match '"c"\s*:\s*"si"\s*,\s*"ok"\s*:\s*false') { break }
    if ($buf -match '"c"\s*:\s*"si"\s*,\s*"ok"\s*:\s*true') { $okSeen = $true }
    if ($buf -match 'Wi-Fi 연결됨|Connected to Wi-Fi') { $wifiOk = $true }   # 뒤쪽은 ③ aws(i2r.link 기반) 펌웨어
    if ($buf -match 'MQTT 접속됨|MQTT connected') { $mqttOk = $true }
    if ($okSeen -and $wifiOk -and ($mqttOk -or $NoMqtt)) { Start-Sleep -Milliseconds 500; $buf += $p.ReadExisting(); break }
    Start-Sleep -Milliseconds 200
  }
  $line = $null
  Write-Host "---- 보드 출력 ----"
  foreach ($l in ($buf -split "`r?`n")) {
    if ($l -match '^\[I2R|^\{|^====|MAC|그룹|서버') { Write-Host (Hide-Secret $l) }
  }
  Write-Host "-------------------"
  if (-not $okSeen) {
    Write-Host "[실패] 보드가 설정을 받지 않았습니다. 보드에 I2R_IoT 예제(02_PLC_Simulator)가 올라가 있는지 확인하세요."
    $code = 1
  } elseif (-not $wifiOk) {
    Write-Host "[확인 필요] Wi-Fi에 연결되지 않았습니다. 비밀번호가 맞는지, 공유기가 2.4GHz인지 확인하고 -AskWifi로 다시 넣어 보세요."
    $code = 3
  } elseif (-not $NoMqtt -and -not $mqttOk) {
    Write-Host "[확인 필요] Wi-Fi는 연결됐지만 MQTT 서버 $Broker 에 아직 접속하지 못했습니다. 잠시 뒤 시뮬레이터 화면을 보세요."
    $code = 4
  } else {
    Write-Host "[성공] Wi-Fi 연결, MQTT $Broker`:$MqttPort 접속. 그룹 $(if ($Group -ne '') { $Group } else { '(보드 MAC)' })"
    $code = 0
  }
} finally {
  $secret = $null
  if ($p.IsOpen) { $p.Close() }
}
exit $code

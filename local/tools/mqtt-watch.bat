@echo off
rem 두 번 누르면 허브 MQTT 메시지를 실시간으로 보여 준다. 끄기: Ctrl+C 또는 창 닫기
rem 옵션 예: mqtt-watch.bat --host 192.168.0.10 --gs
chcp 65001 >nul
cd /d "%~dp0"
python mqtt-watch.py --gs %*
pause

#!/usr/bin/env bash
# PC 의 setup-server.ps1 이 SSH 로 부르는 도우미 (명령에 한글, 따옴표를 넣지 않으려고 따로 둠)
#   status.sh prep   올린 꾸러미의 CR 을 빼고 문법 확인
#   status.sh done   지금까지 끝난 설치 횟수 (I2R_INSTALL_DONE 줄 수)
#   status.sh step   마지막 설치의 마지막 진행 줄
#   status.sh result 마지막 설치의 점검 결과 줄 (결과|항목|결과)
#   status.sh env    계정 파일 (PC 가 aws/my_server/server.env 로 저장. 화면에 찍지 않음)
L=/var/log/i2r-install.log
P=/tmp/i2r-pkg
last() { [ -f "$L" ] && tac "$L" | sed '/^==== .* 0\. /q' | tac; }
case "${1:-}" in
  prep) find "$P" -name '*.sh' -o -name '*.py' | xargs sed -i 's/\r$//' && bash -n "$P/install/install.sh" && python3 -m py_compile "$P/backend/i2r_backend.py" && echo PREP_OK ;;
  done) if [ -f "$L" ]; then grep -c I2R_INSTALL_DONE "$L" || true; else echo 0; fi ;;
  step) last | grep '^====' | tail -1 ;;
  result) last | grep '^결과|' ;;
  env) cat /etc/i2r/server.env ;;
  *) echo "usage: status.sh prep|done|step|result|env"; exit 1 ;;
esac

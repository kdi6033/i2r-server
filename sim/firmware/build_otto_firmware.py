"""Otto 시뮬레이터용 프로그램(sim/otto-firmware/otto-sim)을 .bin 으로 만든다.

Otto 시뮬레이터 화면(http://localhost:8000/otto)의 [USB로 로봇에 프로그램 쓰기]가 이 파일들을 브라우저로 로봇에 쓴다.
otto-sim 소스, OttoI2R, I2R_IoT 가 바뀌면 이 스크립트를 다시 돌리고 커밋한다.

  python build_otto_firmware.py
  python build_otto_firmware.py --library D:/homepage/OttoI2R    설치된 것 대신 이 폴더의 라이브러리로
  python build_otto_firmware.py --cli <arduino-cli 경로>

결과: sim/firmware/otto/ 에 bootloader.bin, partitions.bin, boot_app0.bin, otto-sim.bin, manifest.json
통합 .bin(merged, 16MB) 은 쓰지 않는다. 그것을 쓰면 NVS(Wi-Fi 설정, 로봇 보정값)와 SPIFFS(내 동작)까지 지워진다.
필요한 것: arduino-cli, esp32:esp32 보드 패키지, 라이브러리 I2R_IoT(0.3.0 이상), OttoI2R(1.1.1 이상), PubSubClient, ArduinoJson
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "otto")
SKETCH_DIR = os.path.normpath(os.path.join(HERE, "..", "otto-firmware", "otto-sim"))
SKETCH = "otto-sim"
FQBN = "esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=custom,PSRAM=opi"  # USB CDC On Boot 은 끈다: Otto 보드의 USB 는 CH340(UART0) 이라 켜면 COM 포트로 말이 오가지 않는다
# ESP32-S3 의 쓰는 위치. 0x9000 ~ 0xDFFF(NVS: Wi-Fi 설정, 보정값)와 0x420000~(SPIFFS: 내 동작)은 쓰지 않는다
PARTS = [("bootloader.bin", 0x0), ("partitions.bin", 0x8000), ("boot_app0.bin", 0xE000)]
APP = ("otto-sim.bin", 0x10000)


def find_cli(given):
    if given:
        return given
    c = shutil.which("arduino-cli")
    if c:
        return c
    ide = r"C:\Program Files\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
    if os.path.exists(ide):
        return ide
    sys.exit("arduino-cli를 찾지 못했습니다. --cli 로 경로를 주세요.")


def run_json(cli, *args):
    out = subprocess.run([cli, *args, "--format", "json"], capture_output=True, check=True)
    return json.loads(out.stdout.decode("utf-8"))


def lib_version(cli, name, given_dir):
    if given_dir:
        with open(os.path.join(given_dir, "library.properties"), encoding="utf-8") as f:
            m = re.search(r"^version=(.+)$", f.read(), re.M)
        return m.group(1).strip() if m else "?"
    for x in run_json(cli, "lib", "list").get("installed_libraries", []):
        lib = x.get("library", {})
        if lib.get("name") == name:
            return lib.get("version")
    sys.exit(f"라이브러리 {name}가 없습니다: arduino-cli lib install {name}")


def ver_tuple(v):
    return tuple(int(x) for x in re.findall(r"\d+", v or "0")[:3])


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def main():
    ap = argparse.ArgumentParser(description="Otto 시뮬레이터용 프로그램 .bin 만들기")
    ap.add_argument("--cli", default=None, help="arduino-cli 경로")
    ap.add_argument("--library", default=None, help="OttoI2R 라이브러리 폴더 (설치된 것 대신)")
    a = ap.parse_args()
    cli = find_cli(a.cli)

    otto_ver = lib_version(cli, "OttoI2R", a.library)
    iot_ver = lib_version(cli, "I2R_IoT", None)
    if ver_tuple(otto_ver) < (1, 1, 1):
        sys.exit(f"OttoI2R {otto_ver} 입니다. 1.1.1 이상이 필요합니다 (엉덩이 범위 45~180 / 0~145). --library 로 새 폴더를 주세요.")
    with open(os.path.join(SKETCH_DIR, SKETCH + ".ino"), encoding="utf-8") as f:
        m = re.search(r'VERSION = "([^"]+)"', f.read())
    version = m.group(1) if m else "?"
    core = next((p.get("installed_version") for p in run_json(cli, "core", "list").get("platforms", [])
                 if p.get("id") == "esp32:esp32"), None)

    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        build = os.path.join(tmp, "build")
        cmd = [cli, "compile", "--fqbn", FQBN, "--build-path", build]
        if a.library:
            cmd += ["--library", a.library]
        print(f"[{SKETCH}] {version} 컴파일 중 (몇 분 걸립니다)...", flush=True)
        r = subprocess.run(cmd + [SKETCH_DIR], capture_output=True)
        if r.returncode != 0:
            sys.stdout.write(r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace"))
            sys.exit("컴파일 실패")
        shutil.copy(os.path.join(build, SKETCH + ".ino.bin"), os.path.join(OUT, APP[0]))
        shutil.copy(os.path.join(build, SKETCH + ".ino.bootloader.bin"), os.path.join(OUT, "bootloader.bin"))
        shutil.copy(os.path.join(build, SKETCH + ".ino.partitions.bin"), os.path.join(OUT, "partitions.bin"))
        shutil.copy(os.path.join(build, "boot_app0.bin"), os.path.join(OUT, "boot_app0.bin"))

    manifest = {
        "sketch": SKETCH, "version": version, "built": time.strftime("%Y-%m-%d"), "chip": "ESP32-S3",
        "fqbn": FQBN, "esp32_core": core, "OttoI2R": otto_ver, "I2R_IoT": iot_ver,
        "parts": [{"file": n, "addr": addr, "sha256": sha256(os.path.join(OUT, n))} for n, addr in PARTS],
        "app": {"file": APP[0], "addr": APP[1], "sha256": sha256(os.path.join(OUT, APP[0]))},
    }
    with open(os.path.join(OUT, "manifest.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
        f.write("\n")
    kb = os.path.getsize(os.path.join(OUT, APP[0])) // 1024
    print(f"완료: {version} ({kb} KB), OttoI2R {otto_ver}, I2R_IoT {iot_ver}, esp32 {core}")


if __name__ == "__main__":
    main()

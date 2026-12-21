"""Otto 시뮬레이터 화면을 standalone Otto 펌웨어에 넣는 sim_page.h 를 만든다.

로봇이 http://otto.local/sim 으로 이 화면을 주고, 3D 그림은 브라우저가 그린다 (ESP32 는 파일만 건넨다).
화면 원본은 하나다: web/otto.html, web/otto/interpreter.js, web/otto/motions.json.
otto.html 은 /sim 으로 열리면 로봇 안에서 열린 것으로 알고 로봇의 /cmd, /ev 를 바로 부른다.

쓰는 법 (원본을 고친 뒤 다시 만들고 펌웨어를 다시 컴파일한다):
    python sim/build_otto_page.py [출력 파일]
출력 파일을 주지 않으면 standalone/i2r-otto/sim_page.h 에 쓴다.
같은 화면이 Otto 키트 예제(kdi6033/otto 의 examples/otto_web_sim)에도 들어 있다. 화면을 고치면 그것도 만든다:
    python sim/build_otto_page.py ../otto/examples/otto_web_sim/sim_page.h
"""
import gzip
import hashlib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FILES = [  # (C 이름, 원본, 로봇 주소, 종류)
    ("SIM_HTML", "web/otto.html", "/sim", "text/html; charset=utf-8"),
    ("SIM_INTERP", "web/otto/interpreter.js", "/otto/interpreter.js", "text/javascript; charset=utf-8"),
    ("SIM_MOTIONS", "web/otto/motions.json", "/otto/motions.json", "application/json; charset=utf-8"),
]


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "standalone", "i2r-otto", "sim_page.h")
    lines = ["// sim_page.h: Otto 시뮬레이터 화면 (gzip). 직접 고치지 말고 i2r-server/sim/build_otto_page.py 로 만든다.",
             "// 원본: i2r-server/sim/web/otto.html, web/otto/interpreter.js, web/otto/motions.json",
             "#pragma once", ""]
    total = 0
    tag = hashlib.sha1()
    for name, src, url, ctype in FILES:
        with open(os.path.join(HERE, src), "rb") as f:
            raw = f.read()
        gz = gzip.compress(raw, compresslevel=9, mtime=0)
        total += len(gz)
        tag.update(gz)
        lines.append(f"// {url}  {src}  {len(raw)} -> {len(gz)} 바이트")
        lines.append(f"const char {name}_URL[] = \"{url}\";")
        lines.append(f"const char {name}_TYPE[] = \"{ctype}\";")
        lines.append(f"const size_t {name}_LEN = {len(gz)};")
        lines.append(f"const uint8_t {name}[] PROGMEM = {{")
        for i in range(0, len(gz), 24):
            lines.append("  " + ",".join(str(b) for b in gz[i:i + 24]) + ",")
        lines.append("};")
        lines.append("")
    # 브라우저 캐시 꼬리표(ETag): 화면 내용이 바뀌면 저절로 바뀐다 (펌웨어 버전을 그대로 두고 화면만 고쳐도 새 화면이 열린다)
    lines.append(f"const char SIM_ETAG[] = \"\\\"{tag.hexdigest()[:16]}\\\"\";")
    lines.append("")
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    print(f"{os.path.normpath(out)}: 파일 {len(FILES)}개, 압축 {total} 바이트")


if __name__ == "__main__":
    main()

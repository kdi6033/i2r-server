# my_sketches - 내가 만든 현장 서버(local) 프로그램

예제(`../i2r-05/` 허브, `../i2r-02/`, `../i2r-03/`, `../i2r-04/` 보드)를 고치지 말고, 고칠 보드 폴더를 여기에 통째로 복사해서 고칩니다.
허브와 보드를 함께 고치면 폴더를 보드마다 하나씩 만듭니다.

```
local/my_sketches/farm_hub/farm_hub.ino   ← 허브 (i2r-05 복사), 폴더 이름 = .ino 이름
local/my_sketches/farm_hub/page.h
local/my_sketches/farm_03/farm_03.ino     ← 보드 (i2r-03 복사)
local/my_sketches/farm_03/ble.ino
```

- 이름은 영문 소문자, 숫자, `_`만 씁니다.
- Claude Code에게 "현장 서버에 ~하는 기능을 넣어 줘"라고 하면 이 폴더 안에 만들고 컴파일, 업로드까지 합니다 ([../README.md](../README.md), 저장소 맨 위 CLAUDE.md 10.5장).
- 이 폴더는 git에 올라가지 않습니다 (이 README만 올라감). `git pull`로 예제를 새로 받아도 내 프로그램은 그대로 남습니다.

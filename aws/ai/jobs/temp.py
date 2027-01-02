"""온도 AI (히터): 이 제어에서만 쓰는 내용.

새 제어(습도 등)를 만들 때는 이 파일을 복사해 같은 이름의 함수들만 바꿉니다.
공통 틀(i2r_ai.py)이 기록 읽기, 에포크 학습, 안전 검사, 보드에 넣기를 합니다.

  1분 온도 변화 = a × (바깥 − 방) + b × 히터
    a: 식는 속도 (단열)      b: 데우는 힘 (히터 세기, 방 크기)
"""
import numpy as np

NAME = "온도"
FIELD = "temp"            # 기록(records)의 칸, 보드 규칙(bs)의 ts
UNIT = "°C"
SIGN = +1                 # 장치를 켜면 값이 올라감 (+1). 제습기처럼 내려가면 -1
WEIGHTS = ("a", "b")      # 배우는 값의 이름. 장치 효과는 늘 마지막
CHECK_ERR = 0.5           # 1시간 뒤 예측이 이만큼(°C)은 맞아야 적용

# 안전 한계. 공통 틀이 강제로 지킨다
LIMITS = {
    "max_on": 30,         # 최대 연속 켜기 (분)
    "rest": 5,            # 쉬기 (분)
    "width": (0.5, 2.0),  # ON 과 OFF 의 차이 (릴레이 보호)
    "day_change": 0.3,    # 하루에 바꿀 수 있는 크기
    "max_jump": 0.5,      # 켜져 있는데 1분에 이보다 많이 떨어지면 문이 열린 것으로 보고 뺌
}

# 우선순위 1(절약) ~ 5(편안함) → λ. 점수의 단위는 "히터가 켜진 분"
LAMBDA = {1: 30, 2: 60, 3: 100, 4: 200, 5: 500}
MU = 0.5                  # 한 번 켜고 끌 때마다 더하는 점수
OUTSIDE = 1.0             # 허용 범위를 벗어난 1분마다 더하는 점수


def start_w(cfg):
    """기록이 없을 때 쓰는 어림값: 히터 W 와 방 평수로 계산."""
    return np.array([0.001, cfg["watt"] / (6050.0 * cfg["pyeong"])])


def table(value, on, cond):
    """X 표 (한 줄 = 1분). 마지막 열은 장치. Y(값의 변화)는 공통 틀이 만든다."""
    return np.column_stack([cond - value, on])


def change(w, value, cond):
    """장치를 뺀 1분 변화 (시뮬레이션용)."""
    return w[0] * (cond - value)


def check(w, cfg):
    """배운 값이 말이 되는지. 이상하면 이유를 돌려준다."""
    a, b = w
    b0 = start_w(cfg)[1]
    if not 0.00005 < a < 0.02:
        return f"식는 속도 a={a:.5f} 가 이상합니다 (바깥 온도, 센서 위치 확인)"
    if not b0 / 3 < b < b0 * 3:
        return f"데우는 힘 b={b:.4f} 가 어림값 {b0:.4f} 과 너무 다릅니다 (히터 전원, 출력 번호, W·평수 확인)"
    return None


def notice(w, cfg, cond):
    """적용은 하지만 사람에게 알릴 것."""
    duty = LIMITS["max_on"] / (LIMITS["max_on"] + LIMITS["rest"])
    if w[1] * duty < w[0] * (cfg["target"] - float(np.min(cond))):
        return "가장 추운 때에는 이 히터로 목표 온도까지 못 올릴 수 있습니다"
    return None


def first_choice(cfg):
    """처음 하루, 배우기 전에 쓰는 (ON, OFF)."""
    return round(cfg["target"] - 0.5, 1), round(cfg["target"], 1)


def bounds(cfg):
    """(ON 최소, OFF 최대)"""
    return cfg["target"] - cfg["tol"] - 0.5, cfg["target"] + cfg["tol"]


def score(sim, cfg):
    """점수 J: 낮을수록 좋다. sim 은 공통 틀의 하루 시뮬레이션 결과."""
    return (sim["on_min"] + LAMBDA[cfg["pref"]] * sim["rmse"] ** 2 + MU * sim["switches"]
            + OUTSIDE * sim["out_min"])

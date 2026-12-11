"""
Bad Apple -> SSD1306 128x64 1bit frame stream
输出 badapple.bin: 每帧 1024 字节, 共 6574 帧 ≈ 6.4 MB

源视频 512x384 (4:3), OLED 128x64 (2:1).
为避免拉伸失真: 把 512x384 缩放到 128x96, 再中间裁剪 64 行 -> 128x64.
像素打包按 SSD1306 页寻址: 8 页 x 128 列, 每字节 LSB=顶部像素, MSB=底部像素.
"""
import cv2
import sys
from pathlib import Path

ASSETS = Path(__file__).resolve().parent.parent / "assets"
SRC = ASSETS / "badapple.mp4"
OUT = ASSETS / "badapple.bin"
W, H = 128, 64
THRESH = 128          # 灰度二值化阈值
TARGET_FPS = 30       # 视频本身 30fps, 逐帧取

cap = cv2.VideoCapture(str(SRC))
if not cap.isOpened():
    sys.exit(f"Cannot open {SRC}")

fps = cap.get(cv2.CAP_PROP_FPS)
total = int(cap.get(cv2.CAP_PROP_FRAME_COUNT))
print(f"Source: {fps:.1f} fps, {total} frames, "
      f"{int(cap.get(cv2.CAP_PROP_FRAME_WIDTH))}x{int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT))}")

step = max(1, round(fps / TARGET_FPS))
out = open(OUT, "wb")
n = 0

while True:
    ret, frame = cap.read()
    if not ret:
        break
    if n % step:
        n += 1
        continue

    # 512x384 -> 128x96 -> 垂直居中裁剪 128x64
    small = cv2.resize(frame, (W, H * 3 // 2), interpolation=cv2.INTER_AREA)
    gray = cv2.cvtColor(small, cv2.COLOR_BGR2GRAY)
    y0 = (small.shape[0] - H) // 2
    gray = gray[y0:y0 + H, :]

    # 二值化: >THRESH 为亮 (黑底白影绘)
    _, bw = cv2.threshold(gray, THRESH, 1, cv2.THRESH_BINARY)

    # SSD1306 页格式: 每字节 8 行, LSB 在上
    buf = bytearray(1024)
    for page in range(8):
        base = page * 128
        for x in range(W):
            b = 0
            for bit in range(8):
                if bw[page * 8 + bit, x]:
                    b |= (1 << bit)
            buf[base + x] = b
    out.write(buf)

    n += 1
    if n % 500 == 0:
        print(f"  {n} frames ...", flush=True)

cap.release()
out.close()
size_mb = OUT.stat().st_size / 1024 / 1024
print(f"Done: {n} frames, {size_mb:.2f} MB -> {OUT}")

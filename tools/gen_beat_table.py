"""
Bad Apple 影绘 PV -> 离线节拍表 (给 PWM 流水灯用)

输入: ba_audio.wav (从 B站影绘版 BV1xx411c79H 提取, 44.1kHz 单声道, 219.196s)
输出:
  beat_table.bin  : 每帧 1 字节 (0~255), 共 6574 字节, 可直接烧进 QSPI Flash
  beat_table.txt  : 可读文本, 每帧一行 "帧号 节拍强度", 便于检查
  beat_preview.png: 节拍强度曲线, 目视检查是否踩在鼓点上

算法: 频谱通量 (spectral flux) 检测节奏瞬态
  1. STFT (汉明窗 1024, hop 512) -> 幅度谱
  2. 相邻帧正差分之和 = 通量, 鼓点处出现峰值
  3. 半秒滑动窗口归一化 -> 0~255
  4. 按 30fps 线性插值到 6574 帧
"""
import numpy as np
import soundfile as sf
from pathlib import Path

BASE = Path(__file__).resolve().parent.parent
WAV = BASE / "assets" / "ba_audio.wav"
BIN_OUT = BASE / "assets" / "beat_table.bin"
TXT_OUT = BASE / "assets" / "beat_table.txt"
PNG_OUT = BASE / "beat_preview.png"

FPS = 30
TOTAL_FRAMES = 6574
NFFT = 1024
HOP = 512

# ---------- 1. 读音频 ----------
y, sr = sf.read(str(WAV), dtype="float32")
if y.ndim > 1:
    y = y.mean(axis=1)
print("audio: sr=%d dur=%.3fs" % (sr, len(y) / sr))

# ---------- 2. STFT 幅度谱 ----------
n_frames = 1 + (len(y) - NFFT) // HOP
window = np.hanning(NFFT).astype(np.float32)
spec = np.empty((n_frames, NFFT // 2 + 1), dtype=np.float32)
for i in range(n_frames):
    seg = y[i * HOP:i * HOP + NFFT] * window
    spec[i] = np.abs(np.fft.rfft(seg))

# ---------- 3. 频谱通量 ----------
diff = spec[1:] - spec[:-1]
flux = np.sum(np.maximum(diff, 0), axis=1)
flux = np.concatenate(([0.0], flux))          # 对齐帧数
hop_time = HOP / sr

# ---------- 4. 平滑 + 归一化 ----------
# 去直流 + 半秒滑动均值归一化, 让强弱段落都有响应
k = max(1, int(0.5 / hop_time))
kernel = np.ones(k, dtype=np.float32) / k
baseline = np.convolve(flux, kernel, mode="same")
energy = np.maximum(flux - baseline, 0)

# 压缩动态范围 (sqrt)
energy = np.sqrt(energy)

# 局部自适应归一化: 每 5 秒窗口按 p99 缩放, 避免开头强鼓点把后面全压小
win = max(1, int(5.0 / hop_time))       # 5 秒 = 约 430 帧
norm = np.empty_like(energy)
for s in range(0, len(energy), win):
    seg = energy[s:s + win]
    p99 = np.percentile(seg, 99)
    if p99 > 1e-6:
        norm[s:s + win] = seg / p99 * 220.0
    else:
        norm[s:s + win] = 0

# 不做额外平滑: 节拍尖峰必须保留, 否则 PWM 没有脉冲感
table_43fps = np.clip(norm, 0, 255).astype(np.uint8)

# ---------- 5. 重采样到 30fps / 6574 帧 ----------
t_src = np.arange(len(table_43fps), dtype=np.float64) * hop_time
t_dst = np.arange(TOTAL_FRAMES, dtype=np.float64) / FPS
table = np.interp(t_dst, t_src, table_43fps.astype(np.float64))
table = np.clip(table, 0, 255).astype(np.uint8)

# ---------- 6. 输出 ----------
BIN_OUT.write_bytes(table.tobytes())
with open(TXT_OUT, "w", encoding="utf-8") as f:
    f.write("# frame intensity(0-255)\n")
    for i, v in enumerate(table):
        f.write("%d %d\n" % (i, v))

# 预览曲线 (纯文本描述 + 简易 PGM 图, 不依赖 matplotlib)
# 用 CSV 形式给 Excel/其他工具画, 这里打印抽样值
print("frames:", len(table), "size:", len(table), "bytes")
print("sample (每 300 帧的最大值/均值):")
for start in range(0, TOTAL_FRAMES, 300):
    seg = table[start:start + 300]
    print("  %4d-%4d  max=%3d  mean=%5.1f" %
          (start, min(start + 299, TOTAL_FRAMES - 1), seg.max(), seg.mean()))
print("written:", BIN_OUT, TXT_OUT)

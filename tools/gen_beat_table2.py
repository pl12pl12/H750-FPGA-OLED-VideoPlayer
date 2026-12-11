"""
Bad Apple -> 节拍表 v2: 亮度呼吸 + 4灯流水 (每帧 2 字节)

输出 beat_table2.bin: 每帧 2 字节
  byte[2*i]   = brightness 0-255  (attack/release 包络后的呼吸亮度)
  byte[2*i+1] = phase 0-3         (当前该亮的 LED 编号, 4灯轮流)

算法:
  1. STFT 频谱通量 -> 原始节拍瞬态 (0-255)
  2. Attack/Release 包络: 快起(30ms)慢落(250ms), 把 33ms 尖峰拉成明显呼吸
  3. 峰值检测: 通量超过阈值且是局部最大 -> 推进一次流水相位 (0->1->2->3->0)
  4. 亮度 = 包络值; 相位 = 当前步数
"""
import numpy as np
import soundfile as sf
from pathlib import Path

BASE = Path(__file__).resolve().parent.parent
WAV = BASE / "assets" / "ba_audio.wav"
OUT = BASE / "assets" / "beat_table2.bin"
FPS = 30
TOTAL = 6574
NFFT, HOP = 1024, 512

# ---------- 1. 频谱通量 ----------
y, sr = sf.read(str(WAV), dtype="float32")
if y.ndim > 1:
    y = y.mean(axis=1)
n_frames = 1 + (len(y) - NFFT) // HOP
window = np.hanning(NFFT).astype(np.float32)
spec = np.empty((n_frames, NFFT // 2 + 1), dtype=np.float32)
for i in range(n_frames):
    spec[i] = np.abs(np.fft.rfft(y[i * HOP:i * HOP + NFFT] * window))
flux = np.concatenate(([0.0], np.sum(np.maximum(spec[1:] - spec[:-1], 0), axis=1)))
flux = np.sqrt(flux)
hop_t = HOP / sr

# ---------- 2. 插值到 30fps ----------
t_src = np.arange(len(flux)) * hop_t
t_dst = np.arange(TOTAL) / FPS
flux30 = np.interp(t_dst, t_src, flux)
if flux30.max() > 0:
    flux30 = flux30 / flux30.max()

# 噪声门: 低于 0.12 的通量归零, 制造明确的"暗段"
# 不加这步, 安静段的底噪会被包络累积成常亮, 呼吸感消失
gate = 0.12
flux30 = np.where(flux30 < gate, 0.0, (flux30 - gate) / (1.0 - gate))

# ---------- 3. 脉冲 + 线性衰减 (快闪慢灭, 明暗对比最强) ----------
# 每个节拍点触发一次: 瞬间到峰值, 然后 200ms(6帧) 线性衰减到 0
# 不用 attack/release 叠加(那样光债堆积 -> LED 常亮, 呼吸感消失)
# 触发阈值全局 0.5: 只保留强拍 -> 40%时间全暗 -> 普通LED上明暗对比最明显
DECAY = 6  # 帧
env = np.zeros(TOTAL, dtype=np.float64)
for i in range(TOTAL):
    if flux30[i] > 0.5:
        env[i] = max(env[i], flux30[i])       # 触发: 只保留强拍, 瞬间到峰值
    if i > 0:
        env[i] = max(env[i], env[i - 1] * (1.0 - 1.0 / DECAY))  # 衰减

bright = np.clip(env * 255, 0, 255).astype(np.uint8)

# ---------- 4. 峰值检测 -> 流水相位 ----------
# 节拍点: flux30 超过阈值且局部最大, 且距上次 >8帧(防连击)
thr = 0.25
min_gap = 8
phase = np.zeros(TOTAL, dtype=np.uint8)
p = 0
last_beat = -min_gap
for i in range(1, TOTAL - 1):
    if (flux30[i] > thr and
        flux30[i] >= flux30[i - 1] and flux30[i] > flux30[i + 1] and
        (i - last_beat) >= min_gap):
        p = (p + 1) % 4
        last_beat = i
    phase[i] = p

# ---------- 5. 输出 ----------
out = np.empty(TOTAL * 2, dtype=np.uint8)
out[0::2] = bright
out[1::2] = phase
OUT.write_bytes(out.tobytes())

# 统计
nz = (bright > 20).sum()
print("frames:", TOTAL, "bytes:", len(out))
print("bright: mean=%.1f max=%d  >20: %.1f%%" %
      (bright.mean(), bright.max(), 100.0 * nz / TOTAL))
print("phase steps:", len(set(phase.tolist())))
for s in range(0, TOTAL, 600):
    seg_b = bright[s:s + 600]
    seg_p = phase[s:s + 600]
    print("  t=%3ds bright mean=%5.1f max=%3d phase range=%d-%d" %
          (s // FPS, seg_b.mean(), seg_b.max(), seg_p.min(), seg_p.max()))
print("written:", OUT)

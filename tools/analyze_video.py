#!/usr/bin/env python3
"""
分析 badapple.bin 的冗余度，评估几种压缩方案的实际体积。
只做"能不能压、能压到多少"的评估，不生成最终数据。
"""
import zlib
import sys
from pathlib import Path

FRAME = 1024
ROOT = Path(__file__).resolve().parent.parent


def load():
    p = ROOT / "assets" / "badapple.bin"
    data = p.read_bytes()
    assert len(data) % FRAME == 0, len(data)
    return data, len(data) // FRAME


def rle_bytes(frame: bytes):
    """(byte, count) 二字节一组的 RLE，返回编码后字节数。"""
    out = 0
    i = 0
    n = len(frame)
    while i < n:
        b = frame[i]
        j = i + 1
        while j < n and frame[j] == b and (j - i) < 255:
            j += 1
        out += 2
        i = j
    return out


def rle_bits(frame: bytes):
    """按位 RLE：输出 (bit, count) 头 + 数据，返回近似字节数。
    编码格式假定为: 每个 run 用 1 字节(count, 最多 255) + 1 bit 数据。
    这里简化成每个 run 占 1 字节 + 记录 bit 值本身不计（保守估算）。
    """
    nbits = len(frame) * 8
    out_bytes = 0
    i = 0
    while i < nbits:
        byte = frame[i >> 3]
        bit = (byte >> (7 - (i & 7))) & 1
        j = i + 1
        while j < nbits and (j - i) < 255:
            nb = frame[j >> 3]
            nb_bit = (nb >> (7 - (j & 7))) & 1
            if nb_bit != bit:
                break
            j += 1
        out_bytes += 1          # 假设 (2bit 长度代码+ 1bit值) 打包后约 1 字节
        i = j
    return out_bytes


def main():
    data, nframes = load()
    print(f"文件 {len(data)} B = {nframes} 帧 x {FRAME} B  ({nframes/30:.1f}s @30fps)\n")

    # --- 1. 帧间重复 ---
    prev = None
    dup = 0
    for i in range(nframes):
        f = data[i * FRAME:(i + 1) * FRAME]
        if prev is not None and f == prev:
            dup += 1
        prev = f
    print(f"[帧间重复] 与上一帧完全相同: {dup} 帧 ({100*dup/nframes:.1f}%)")

    # --- 2. 整片 zlib（参考上限） ---
    z9 = len(zlib.compress(data, 9))
    print(f"[整片 zlib-9]  {z9:>9} B  = {100*z9/len(data):.1f}%  ({z9/1024/1024:.2f} MB)")

    # --- 3. 逐帧独立 RLE ---
    tot_byte = sum(rle_bytes(data[i*FRAME:(i+1)*FRAME]) for i in range(nframes))
    print(f"[逐帧 字节RLE] {tot_byte:>9} B  = {100*tot_byte/len(data):.1f}%")

    # --- 4. 逐帧独立 位RLE ---
    tot_bit = sum(rle_bits(data[i*FRAME:(i+1)*FRAME]) for i in range(nframes))
    print(f"[逐帧 位RLE ] {tot_bit:>9} B  = {100*tot_bit/len(data):.1f}%")

    # --- 5. 帧间 XOR 后的字节 RLE（顺序解码） ---
    tot_delta = 0
    prev = bytes(FRAME)
    changed_avg = 0
    for i in range(nframes):
        f = data[i*FRAME:(i+1)*FRAME]
        d = bytes(a ^ b for a, b in zip(f, prev))
        changed_avg += sum(1 for x in d if x)
        tot_delta += rle_bytes(d)
        prev = f
    print(f"[XOR+RLE   ] {tot_delta:>9} B  = {100*tot_delta/len(data):.1f}%")
    print(f"             平均每帧只有 {changed_avg/nframes:.1f}/{FRAME} 字节发生变化"
          f" ({100*changed_avg/nframes/FRAME:.1f}%)")

    # --- 6. 帧间 XOR 后 zlib（顺序解码的参考） ---
    delta_all = bytearray()
    prev = bytes(FRAME)
    for i in range(nframes):
        f = data[i*FRAME:(i+1)*FRAME]
        delta_all += bytes(a ^ b for a, b in zip(f, prev))
        prev = f
    zd = len(zlib.compress(bytes(delta_all), 9))
    print(f"[XOR+zlib-9]  {zd:>9} B  = {100*zd/len(data):.1f}%  ({zd/1024/1024:.2f} MB)\n")

    # --- 7. 降帧率 ---
    for fps in (15, 20, 24):
        keep = nframes * fps // 30
        print(f"[降到 {fps}fps] {keep} 帧, 未压缩 {keep*FRAME/1024/1024:.2f} MB, "
              f"XOR+RLE 估计 {keep*FRAME*tot_delta/(nframes*FRAME)/1024/1024:.2f} MB")


if __name__ == "__main__":
    main()

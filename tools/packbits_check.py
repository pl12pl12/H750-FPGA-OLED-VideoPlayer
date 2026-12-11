#!/usr/bin/env python3
"""
验证 PackBits 编码的实际压缩率与往返正确性。

格式（经典 PackBits，TIFF 同款），逐帧独立，帧与帧之间**直接拼接、无长度前缀**：
    0x00..0x7F : 后跟 (n+1) 个 literal 字节          (1..128)
    0x81..0xFF : 后跟 1 个字节, 重复 (257-n) 次       (2..128)
    0x80       : 无操作(skip)

因为一帧固定要解出 1024 字节，所以不需要长度前缀——解码到输出满 1024 就换下一帧。
"""
import sys
from pathlib import Path

FRAME = 1024
ROOT = Path(__file__).resolve().parent.parent


def packbits_encode(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        # 先看是否能形成 repeat run
        j = i + 1
        while j < n and data[j] == data[i] and (j - i) < 128:
            j += 1
        run = j - i
        if run >= 2:
            out.append((257 - run) & 0xFF)   # 257-run -> run=(257-code), 2..128
            out.append(data[i])
            i = j
            continue
        # literal run：一直收集到下一个"至少 2 个连续相同"的位置，最多 128
        k = i + 1
        while k < n and (k - i) < 128:
            # 若从 k 开始有 >=2 个相同，则在此切断
            if k + 1 < n and data[k] == data[k + 1]:
                break
            k += 1
        out.append(k - i - 1)            # n-1 -> literal count = code+1
        out += data[i:k]
        i = k
    return bytes(out)


def packbits_decode(stream: bytes, out_len: int) -> bytes:
    out = bytearray()
    i = 0
    while len(out) < out_len:
        ctrl = stream[i]
        i += 1
        if ctrl < 0x80:
            cnt = ctrl + 1
            out += stream[i:i + cnt]
            i += cnt
        elif ctrl > 0x80:
            cnt = 257 - ctrl
            b = stream[i]
            i += 1
            out += bytes([b]) * cnt
        # 0x80: skip
    return bytes(out)


def load():
    data = (ROOT / "assets" / "badapple.bin").read_bytes()
    return data, len(data) // FRAME


def main():
    data, nframes = load()

    # ---- 逐帧独立编码 ----
    parts = []
    for i in range(nframes):
        parts.append(packbits_encode(data[i * FRAME:(i + 1) * FRAME]))
    total = sum(len(p) for p in parts)
    print(f"帧数 {nframes}, 原始 {len(data)} B")
    print(f"PackBits 逐帧:  {total} B = {100*total/len(data):.2f}%  "
          f"({total/1024/1024:.2f} MB),  平均 {total/nframes:.1f} B/帧")

    # ---- 拼接成单流（无长度前缀），验证顺序解码 ----
    stream = b"".join(parts)
    assert len(stream) == total
    pos = 0
    bad = 0
    for i in range(nframes):
        # 解码一帧需要消耗多少输入？按 packbits_decode 的需求逐帧切
        j = pos
        out = bytearray()
        while len(out) < FRAME:
            ctrl = stream[j]
            j += 1
            if ctrl < 0x80:
                cnt = ctrl + 1
                out += stream[j:j + cnt]
                j += cnt
            elif ctrl > 0x80:
                cnt = 257 - ctrl
                out += bytes([stream[j]]) * cnt
                j += 1
        if out != data[i * FRAME:(i + 1) * FRAME]:
            bad += 1
            if bad <= 3:
                print(f"  第 {i} 帧解码不一致！")
        pos = j
    print(f"顺序单流解码: {'全部一致' if bad == 0 else f'{bad} 帧不一致'}, "
          f"消耗 {pos}/{len(stream)} 字节")

    # ---- 对比：XOR 上一帧后再 PackBits（顺序解码） ----
    tot_delta = 0
    prev = bytes(FRAME)
    for i in range(nframes):
        f = data[i * FRAME:(i + 1) * FRAME]
        d = bytes(a ^ b for a, b in zip(f, prev))
        tot_delta += len(packbits_encode(d))
        prev = f
    print(f"XOR+PackBits:  {tot_delta} B = {100*tot_delta/len(data):.2f}%")

    # ---- 对比：整片 zlib 参考 ----
    import zlib
    z = len(zlib.compress(data, 9))
    print(f"整片 zlib-9:   {z} B = {100*z/len(data):.2f}%  (需要 inflate, 仅参考)")

    # ---- 纯 0x00 帧（演示极端情况）----
    zero = bytes(FRAME)
    print(f"全 0 帧编码后: {len(packbits_encode(zero))} B")


if __name__ == "__main__":
    main()

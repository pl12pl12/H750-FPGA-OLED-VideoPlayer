#!/usr/bin/env python3
"""
PackBits 编解码（与 MCU 端 App/Src/packbits.c 完全对应）。

编码格式（逐帧独立，帧与帧直接拼接、无长度前缀）：
    0x00..0x7F : 后跟 (n+1) 个 literal 字节            (1..128)
    0x81..0xFF : 后跟 1 个字节, 重复 (257-n) 次         (2..128)
    0x80       : 无操作(skip)

解码到输出满固定长度(1024)就换下一帧，所以不需要长度表。
"""


def packbits_encode(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        # repeat run?
        j = i + 1
        while j < n and data[j] == data[i] and (j - i) < 128:
            j += 1
        run = j - i
        if run >= 2:
            out.append((257 - run) & 0xFF)
            out.append(data[i])
            i = j
            continue
        # literal run: 收集到下一个 >=2 的连续相同之前，最多 128
        k = i + 1
        while k < n and (k - i) < 128:
            if k + 1 < n and data[k] == data[k + 1]:
                break
            k += 1
        out.append(k - i - 1)
        out += data[i:k]
        i = k
    return bytes(out)


def packbits_decode(stream: bytes, pos: int, out_len: int):
    """从 pos 开始解码一帧，返回 (data, 新位置)。"""
    out = bytearray()
    n = len(stream)
    while len(out) < out_len:
        ctrl = stream[pos]
        pos += 1
        if ctrl < 0x80:
            cnt = ctrl + 1
            out += stream[pos:pos + cnt]
            pos += cnt
        elif ctrl > 0x80:
            cnt = 257 - ctrl
            out += bytes([stream[pos]]) * cnt
            pos += 1
    return bytes(out), pos

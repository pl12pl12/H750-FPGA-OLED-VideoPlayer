#!/usr/bin/env python3
"""
把 badapple.bin 压成 /video.rle（带帧索引，支持随机跳转 / 倒放）。

格式（小端）：
    偏移 0   : 'V','R','L','E'
    偏移 4   : version        = 1
    偏移 8   : frame_count
    偏移 12  : index_offset   = 16
    偏移 16  : 索引  frame_count × u32（每帧数据的绝对文件偏移）
    偏移 16+4*N : 帧数据（逐帧 PackBits，帧与帧直接拼接）

用法: python tools/gen_video_rle.py
"""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from packbits import packbits_encode, packbits_decode

FRAME = 1024
MAGIC = b"VRLE"
VERSION = 1
HEADER = 16

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "assets" / "badapple.bin"
DST = ROOT / "assets" / "video.rle"


def main():
    data = SRC.read_bytes()
    if len(data) % FRAME:
        print(f"源文件长度 {len(data)} 不是 {FRAME} 的整数倍")
        return 1
    nframes = len(data) // FRAME

    parts = [packbits_encode(data[i * FRAME:(i + 1) * FRAME]) for i in range(nframes)]

    index_off = HEADER
    data_off = HEADER + 4 * nframes

    offsets = []
    cur = data_off
    for p in parts:
        offsets.append(cur)
        cur += len(p)

    stream = b"".join(parts)
    total = data_off + len(stream)

    out = bytearray()
    out += MAGIC
    out += struct.pack("<I", VERSION)
    out += struct.pack("<I", nframes)
    out += struct.pack("<I", index_off)
    for o in offsets:
        out += struct.pack("<I", o)
    out += stream

    assert len(out) == total, (len(out), total)
    DST.write_bytes(out)

    # ---- 自检 1: 顺序解码逐帧还原 ----
    blob = bytes(out)
    pos = offsets[0]
    for i in range(nframes):
        frame, pos = packbits_decode(blob, pos, FRAME)
        if frame != data[i * FRAME:(i + 1) * FRAME]:
            print(f"顺序解码失败: 第 {i} 帧")
            return 1
    assert pos == total, (pos, total)

    # ---- 自检 2: 按索引随机跳转 30 帧, 必须与顺序解码一致 ----
    idx_bytes = blob[index_off:index_off + 4 * nframes]
    samples = list(range(0, nframes, max(1, nframes // 30)))[:40]
    for i in samples:
        off = struct.unpack_from("<I", idx_bytes, 4 * i)[0]
        frame, _ = packbits_decode(blob, off, FRAME)
        if frame != data[i * FRAME:(i + 1) * FRAME]:
            print(f"索引跳转解码失败: 第 {i} 帧 (off=0x{off:X})")
            return 1

    out_crc = zlib.crc32(blob) & 0xFFFFFFFF
    print(f"源  badapple.bin : {len(data)} B ({nframes} 帧)")
    print(f"出  video.rle    : {total} B  (帧数据 {len(stream)} + 索引 {4*nframes} + 头 {HEADER})")
    print(f"    压缩率 {100*len(stream)/len(data):.2f}%，整体 {100*total/len(data):.2f}%，"
          f"平均 {len(stream)/nframes:.1f} B/帧")
    print(f"    CRC32 = 0x{out_crc:08X}")
    print(f"自检: 顺序 {nframes} 帧 + 索引随机 {len(samples)} 帧 全部一致")
    return 0


if __name__ == "__main__":
    sys.exit(main())

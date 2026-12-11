#!/usr/bin/env python3
"""
flash_burn.py 的离线自检（不需要硬件、不需要串口）。

用一个假串口对象 + 按 bootloader.c / ymodem.c 逐条复刻的接收端，
把完整的两文件 YMODEM 流程跑一遍，验证：
  * 文件名包格式、序号、CRC16
  * 数据包 128B / 序号递增 / CRC16
  * 关键字路由（badapple -> 视频, beat_table -> 节拍）
  * EOT 后切到下一个文件的 'C' 握手
  * 数据落盘内容与源文件逐字节一致

用法: python flash_burn_selftest.py
"""
import sys
import time
from collections import deque

sys.path.insert(0, ".")
import flash_burn as fb

SOH, EOT, ACK, NAK, CAN, CRC_REQ = 0x01, 0x04, 0x06, 0x15, 0x18, 0x43
PKG = 128


def crc16(data: bytes) -> int:
    crc = 0x0000
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


class FakeBootloader:
    """复刻 bootloader.c + ymodem.c 的接收端。

    每个"文件"对应 bl_receive(keyword, max_bytes)：
      发 'C' -> 等文件名包 -> 校验关键字 -> 收数据包 -> EOT -> 下一个
    """

    def __init__(self, expected):
        # expected: [(keyword, max_bytes)]
        self.tx = deque()
        self.rxbuf = bytearray()
        self.expected = expected
        self.fi = 0
        self.state = "await_header"     # await_header / await_data
        self.seq_exp = 0
        self.file_size = 0
        self.written = 0
        self.storage = bytearray()
        self.files_data = []              # 每个文件收完后存一份, 供完整性比对
        self.text = bytearray()
        self.errors = []
        self.aborted = False

    # ---- Bootloader 的动作 ----
    def start(self, preface=None):
        """preface: 先发一段 ASCII 日志(模拟 Player 或 Bootloader 的打印)。"""
        if preface:
            self._print(preface)
            for ch in preface:
                self.tx.append(bytes([ord(ch)]))
        self._send_ctrl(CRC_REQ)

    def _send_ctrl(self, b):
        self.tx.append(bytes([b]))

    def _print(self, s):
        self.text += s.encode("utf-8")

    # ---- 串口 -> MCU ----
    def feed(self, data: bytes):
        self.rxbuf += data
        self._process()

    def _process(self):
        while self.rxbuf and not self.aborted:
            b0 = self.rxbuf[0]

            if b0 == CAN:
                self.aborted = True
                self.errors.append("CAN received, aborted")
                return

            if self.state == "await_header":
                if b0 == EOT:
                    del self.rxbuf[0]
                    self._send_ctrl(ACK)
                    self._print("[YM] DONE")
                    self._next_file()
                    continue
                if b0 != SOH:
                    del self.rxbuf[0]            # 噪声丢弃
                    continue
                if len(self.rxbuf) < 1 + PKG + 4:
                    return                        # 还没收齐
                self._handle_packet()
                continue

            if self.state == "await_data":
                if b0 == EOT:
                    del self.rxbuf[0]
                    self._send_ctrl(ACK)
                    self._print("[YM] DONE")
                    self._next_file()
                    continue
                if b0 != SOH:
                    del self.rxbuf[0]
                    continue
                if len(self.rxbuf) < 1 + PKG + 4:
                    return
                self._handle_packet()
                continue

    def _handle_packet(self):
        pkt = self.rxbuf[:1 + PKG + 4]
        seq, nseq = pkt[1], pkt[2]
        payload = pkt[3:3 + PKG]
        crc_r = (pkt[3 + PKG] << 8) | pkt[4 + PKG]
        crc_c = crc16(payload)

        if (seq + nseq) & 0xFF != 0xFF:
            self._send_ctrl(NAK)
            del self.rxbuf[:1 + PKG + 4]
            self.errors.append("序号取反校验失败")
            return

        if crc_r != crc_c:
            self._send_ctrl(NAK)
            del self.rxbuf[:1 + PKG + 4]
            self.errors.append(f"CRC mismatch seq={seq}")
            return

        if self.state == "await_header":
            # 文件名包
            name, size = self._parse_header(payload)
            kw, max_bytes = self.expected[self.fi]
            self._print(f"[YM] file=\"{name}\" size={size}")
            if kw not in name.lower():
                self._print("[YM] unexpected file, abort")
                self._send_ctrl(CAN)
                self._send_ctrl(CAN)
                self.aborted = True
                self.errors.append(f"file name {name!r} does not contain keyword {kw!r}")
                return
            if size > max_bytes:
                self._send_ctrl(NAK)
                self.errors.append(f"file {size}B exceeds limit {max_bytes}B")
                return
            self.file_size = size
            self.written = 0
            self.seq_exp = 1
            self.storage = bytearray()
            self.state = "await_data"
            self._send_ctrl(ACK)
            del self.rxbuf[:1 + PKG + 4]
            return

        # 数据包
        if seq != self.seq_exp:
            self._send_ctrl(NAK)
            del self.rxbuf[:1 + PKG + 4]
            self.errors.append(f"data seq {seq} != expected {self.seq_exp}")
            return

        n = min(PKG, max(0, self.file_size - self.written))
        if n > 0:
            self.storage += payload[:n]
            self.written += n
        self.seq_exp = (self.seq_exp + 1) & 0xFF
        self._send_ctrl(ACK)
        del self.rxbuf[:1 + PKG + 4]

    def _parse_header(self, payload: bytes):
        i = 0
        while i < PKG and payload[i] != 0:
            i += 1
        name = payload[:i].decode("ascii", "ignore")
        i += 1
        size = 0
        while i < PKG and ord("0") <= payload[i] <= ord("7"):
            size = (size << 3) + (payload[i] - ord("0"))
            i += 1
        return name, size

    def _next_file(self):
        self.files_data.append(bytes(self.storage))
        self.fi += 1
        if self.fi < len(self.expected):
            self.state = "await_header"
            self._print("[BL] send file containing ...")
            self._send_ctrl(CRC_REQ)          # 下一个文件重新发 'C'
        else:
            self.aborted = True               # 全部完成
            self._print("[BL] ALL OK")


class FakeSerial:
    """只实现 flash_burn 用到的那几个方法。"""

    def __init__(self, mcu: FakeBootloader):
        self.mcu = mcu
        self.timeout = 0.2

    def reset_input_buffer(self):
        self.mcu.tx.clear()

    def write(self, data: bytes):
        self.mcu.feed(bytes(data))
        return len(data)

    def flush(self):
        pass

    def read(self, n=1):
        if self.mcu.tx:
            return self.mcu.tx.popleft()
        return b""

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False


def run_case(name, files, expected, expect_complete=True, preface=None):
    mcu = FakeBootloader(expected)
    mcu.start(preface=preface)
    ser = FakeSerial(mcu)

    print(f"\n===== {name} =====")
    ok = True
    try:
        sent = fb.burn(ser, files, chunk=16, delay=0.0, wait_c_first=5.0, wait_c_next=5.0)
        print(f"  sent {sent} B")
    except Exception as e:
        ok = False
        print(f"  exception: {e}")

    print(f"  MCU: files_done={mcu.fi}/{len(expected)} aborted={mcu.aborted}")
    if mcu.errors:
        print(f"  MCU errors: {mcu.errors[:4]}")

    all_good = True
    if expect_complete:
        if not ok:
            print("  FAIL: sender did not finish")
            all_good = False
        if mcu.errors:
            print("  FAIL: receiver reported errors")
            all_good = False
        if mcu.fi != len(expected):
            print("  FAIL: not all files transferred")
            all_good = False

        # 落盘内容必须与源文件逐字节一致
        for i, (path, _kw) in enumerate(files):
            src = open(path, "rb").read()
            if i >= len(mcu.files_data):
                print(f"  FAIL: {path} 未收到")
                all_good = False
                continue
            got = mcu.files_data[i]
            if len(got) != len(src):
                print(f"  FAIL: {path} 长度 {len(got)} != 源 {len(src)}")
                all_good = False
            elif got != src:
                bad = next(j for j in range(len(src)) if got[j] != src[j])
                print(f"  FAIL: {path} 在偏移 {bad} 处不一致")
                all_good = False
            else:
                print(f"  content OK: {path} ({len(src)} B 逐字节一致)")
    else:
        # 应没能完成全部: 要么被 Bootloader 拒绝, 要么它还在等下一个文件
        if mcu.fi == len(expected):
            print("  FAIL: unexpectedly completed all files")
            all_good = False

    print("  ->", "PASS" if all_good else "FAIL")
    return all_good


def main():
    import os
    os.chdir(os.path.dirname(os.path.abspath(__file__)))

    files = [("assets/video.rle", "video"), ("assets/beat_table2.bin", "beat")]
    # Bootloader 侧的上限: video 不设上限(按需), beat 13148
    expected = [("video", 4 * 1024 * 1024), ("beat", 6574 * 2)]

    results = []

    # 用例 1: 正常双文件
    results.append(run_case("normal: video + beat", files, expected, expect_complete=True))

    # 用例 2: 顺序发反了(Bootloader 先等 video, 收到 beat 应拒绝)
    results.append(run_case("wrong order: beat first",
                            [("assets/beat_table2.bin", "beat"), ("assets/video.rle", "video")],
                            expected, expect_complete=False))

    # 用例 3: 只发一个文件 -> Bootloader 还在等第二个, 数据不完整
    results.append(run_case("video only", [files[0]], expected, expect_complete=False))

    # 用例 4: 启动前有大量 ASCII 日志, 且日志里含 'C' 字符(如 "video CRC OK")
    #         脚本必须忽略日志里的 C, 只认行尾那个真正的 YMODEM 'C'
    preface = "[PLAY] beat table OK (13148 B)\r\n[PLAY] video CRC OK (6730752 B)\r\n"
    results.append(run_case("log text containing 'C' before real C",
                            files, expected, expect_complete=True, preface=preface))

    print("\n==== 汇总 ====")
    for i, r in enumerate(results, 1):
        print(f"  case{i}: {'PASS' if r else 'FAIL'}")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""
用 YMODEM(128B SOH) 把 视频 + 节拍表 烧进 H750 的 QSPI Flash。

用法:
    python flash_burn.py COM3                    # 默认 921600
    python flash_burn.py COM3 115200             # 旧波特率
    python flash_burn.py COM3 921600 --chunk 16 --delay 0.5

流程(Bootloader 端按文件名路由):
    1) 等 MCU 发 'C'(擦除完成后才会发, 约 60~90s)
    2) 发 badapple.bin   -> 视频区 0x000000
    3) 再等 'C', 发 beat_table2.bin -> 节拍区 0x66D000
    4) 最后 Bootloader 自己写元数据头并整片回读校验, 打印 "ALL OK"

协议细节:
    文件名包: SOH 00 FF "name\\0<size八进制>\\0" 填充 0x1A  CRC16
    数据包  : SOH seq ~seq 128B data  CRC16  (不足补 0x1A)
    结束    : EOT, 等 ACK
    CRC16   : XMODEM 多项式 0x1021, 初值 0x0000, 不反射
"""
import argparse
import os
import sys
import time

SOH = 0x01
EOT = 0x04
ACK = 0x06
NAK = 0x15
CAN = 0x18
CRC_REQ = 0x43          # 'C'

PKG = 128               # YMODEM-128: 133 字节/帧
DEFAULT_BAUD = 921600

# (文件名, Bootloader 路由关键字)。顺序必须与 Bootloader 的等待顺序一致
# (文件名, Bootloader 路由关键字)。顺序必须与 Bootloader 的等待顺序一致:
#   先 /video.rle (含 'video'), 再 /beat.bin (含 'beat')
DEFAULT_FILES = [
    ("assets/video.rle", "video"),
    ("assets/beat_table2.bin", "beat"),
]


def log(*a):
    print(*a, flush=True)


def crc16_xmodem(data: bytes) -> int:
    crc = 0x0000
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def build_packet(seq: int, payload: bytes) -> bytes:
    assert len(payload) == PKG, f"payload must be {PKG}B, got {len(payload)}"
    pkt = bytes([SOH, seq & 0xFF, (~seq) & 0xFF]) + payload
    crc = crc16_xmodem(payload)
    return pkt + bytes([crc >> 8, crc & 0xFF])


class McuText:
    """把 MCU 打印的 ASCII 混流挑出来显示(YMODEM 控制字节会被过滤掉)。"""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, b: int):
        if 0x20 <= b <= 0x7E or b in (0x0D, 0x0A):
            self.buf.append(b)
        elif b == 0x09:
            self.buf.append(b)

    def flush(self, prefix: str = "    [MCU]"):
        # 只保留至少 3 个连续可打印字符的行, 过滤零散噪声
        text = bytes(self.buf).decode("ascii", "ignore")
        self.buf.clear()
        for line in text.replace("\r", "").split("\n"):
            line = line.strip()
            if len(line) >= 3:
                log(f"{prefix} {line}")


def send_frame(ser, frame: bytes, chunk: int, delay: float):
    """分块写规避 CH340 连续写截断。chunk<=0 表示一次写完。"""
    if chunk <= 0:
        ser.write(frame)
        ser.flush()
        return
    for i in range(0, len(frame), chunk):
        ser.write(frame[i:i + chunk])
        ser.flush()
        if delay > 0:
            time.sleep(delay)


def wait_for(ser, wanted: int, timeout: float, label: str, mcu: McuText,
             ignore_nak: bool = False, heartbeat: bool = False) -> bool:
    """等指定字节; MCU 的 ASCII 打印会被收集并显示。

    防误判: 'C'(0x43) 同时也是可打印字符, Player 启动会打印
    "video CRC OK" 这类文字。所以只有在 'C' **前面不是可打印字符**时才认它
    (Bootloader 发 'C' 之前一定是行尾或 ACK), 否则当成日志文本跳过。

    heartbeat=True 时每 10s 打印一次等待进度(擦除要 60~90s, 否则看着像卡死)。
    """
    t_start = time.time()
    deadline = t_start + timeout
    prev_printable = False
    last_hb = t_start
    while time.time() < deadline:
        b = ser.read(1)
        if not b:
            if heartbeat and (time.time() - last_hb) >= 3.0:
                # 先把 MCU 已经打印的内容刷出来, 否则长时间等待时看不到板子进展
                mcu.flush()
                log(f"    ... 仍在等 {label}  (已 {int(time.time() - t_start)}s / {int(timeout)}s)")
                last_hb = time.time()
            continue
        c = b[0]
        if c == wanted:
            if (wanted == CRC_REQ) and prev_printable:
                mcu.feed(c)                  # 是日志里的 'C', 不是 YMODEM 请求
                prev_printable = True
                continue
            mcu.flush()
            return True
        if c == NAK:
            if ignore_nak:
                prev_printable = False
                continue
            mcu.flush()
            return False
        if c == CAN:
            mcu.flush()
            raise RuntimeError(f"[{label}] MCU 发 CAN, 已中止")
        prev_printable = (0x20 <= c <= 0x7E) or (c == 0x09)
        mcu.feed(c)
    mcu.flush()
    raise TimeoutError(f"[{label}] 等待超时 {timeout}s")


def send_one_file(ser, path: str, keyword: str, *, chunk: int, delay: float,
                  wait_c: float, limit: int, mcu: McuText):
    """等 'C' -> 发文件名包 -> 发数据包 -> 发 EOT。返回发送的字节数。"""
    data = open(path, "rb").read()
    total = len(data)
    npkt = (total + PKG - 1) // PKG

    log(f"  file: {os.path.basename(path)}  {total}B  {npkt} 包  (关键字 '{keyword}')")

    # 1. 等 MCU 的 'C'
    log(f"  等 'C' (擦除完成后才会来, 最长 {int(wait_c)}s) ...")
    if not wait_for(ser, CRC_REQ, wait_c, "等'C'", mcu, ignore_nak=True, heartbeat=True):
        raise RuntimeError("没等到 'C'")
    log("  收到 'C', 开始传送")

    # 2. 文件名包: seq=0, payload = "name\0<size_oct>\0" 填充
    fname = os.path.basename(path).encode("ascii")
    header = fname + b"\0" + format(total, "o").encode("ascii") + b"\0"
    fpayload = header.ljust(PKG, b"\x1a")
    fpkt = build_packet(0, fpayload)

    ok = False
    for retry in range(6):
        send_frame(ser, fpkt, chunk, delay)
        try:
            if wait_for(ser, ACK, 5, "文件名包", mcu):
                ok = True
                break
            log(f"    文件名包被 NAK, 重试 {retry + 1}/6")
        except TimeoutError:
            log(f"    文件名包超时, 重试 {retry + 1}/6")
    if not ok:
        raise RuntimeError("文件名包连续失败")
    log("  文件名包 ACK")

    # 3. 数据包
    run_pkt = min(npkt, limit) if limit > 0 else npkt
    t0 = time.time()
    seq = 1
    idx = 0
    while idx < run_pkt:
        payload = data[idx * PKG:(idx + 1) * PKG].ljust(PKG, b"\x1a")
        frame = build_packet(seq, payload)

        ok = False
        for retry in range(6):
            send_frame(ser, frame, chunk, delay)
            try:
                if wait_for(ser, ACK, 5, f"第{idx}包", mcu):
                    ok = True
                    break
                log(f"    第 {idx} 包 NAK, 重试 {retry + 1}/6")
            except TimeoutError:
                log(f"    第 {idx} 包超时, 重试 {retry + 1}/6")
        if not ok:
            raise RuntimeError(f"第 {idx} 包连续失败")

        idx += 1
        seq = (seq + 1) & 0xFF
        if idx % 200 == 0 or idx == run_pkt:
            el = time.time() - t0
            log(f"    {idx}/{run_pkt} 包  {idx * PKG / 1024 / 1024:.2f} MB  "
                f"{el:.1f}s  {idx * PKG / 1024 / el:.1f} KB/s")

    # 4. EOT
    ser.write(bytes([EOT]))
    ser.flush()
    if not wait_for(ser, ACK, 20, "EOT", mcu, ignore_nak=True):
        raise RuntimeError("EOT 没被 ACK")

    log(f"  完成: {run_pkt} 包, {time.time() - t0:.1f}s")
    if limit > 0:
        log(f"  *** 测试模式: 只发了前 {run_pkt}/{npkt} 包, Flash 是残缺的 ***")
    return run_pkt * PKG


def burn(ser, files, *, chunk=16, delay=0.0005, wait_c_first=180.0,
         wait_c_next=30.0, limit=0):
    """对 serial 端口对象依次烧录所有文件。返回烧录的字节数之和。

    注意: 这里**不做** reset_input_buffer()。Bootloader 擦除完就会发 'C',
    如果在等到它之前清空接收缓冲, 会把那个 'C' 丢掉, 于是死等。
    清缓冲请由调用方在打开端口、且板子还没开始发 'C' 时做。
    """
    mcu = McuText()
    total_bytes = 0
    for i, (path, keyword) in enumerate(files):
        if not os.path.exists(path):
            raise FileNotFoundError(path)
        log(f"[{i + 1}/{len(files)}] {path}")
        total_bytes += send_one_file(
            ser, path, keyword,
            chunk=chunk, delay=delay,
            wait_c=(wait_c_first if i == 0 else wait_c_next),
            limit=limit, mcu=mcu,
        )
    return total_bytes


def main():
    ap = argparse.ArgumentParser(description="YMODEM 烧录 视频 + 节拍表 到 H750 QSPI Flash")
    ap.add_argument("port", help="串口号, 如 COM3")
    ap.add_argument("baud", nargs="?", type=int, default=DEFAULT_BAUD, help=f"波特率(默认 {DEFAULT_BAUD})")
    ap.add_argument("--chunk", type=int, default=16, help="串口分块字节数, 0=一次发完(默认 16)")
    ap.add_argument("--delay", type=float, default=0.5, help="分块间隔 ms (默认 0.5)")
    ap.add_argument("--wait-c", type=float, default=180.0, help="第一个文件等 'C' 的秒数(默认 180)")
    ap.add_argument("--limit", type=int, default=0, help="测试用: 只发前 N 包")
    ap.add_argument("--file", action="append", metavar="PATH:KEYWORD",
                    help="覆盖默认文件列表, 可重复; 例 --file badapple.bin:badapple")
    a = ap.parse_args()

    files = DEFAULT_FILES
    if a.file:
        files = []
        for spec in a.file:
            path, _, kw = spec.partition(":")
            files.append((path, kw or ""))

    import serial
    log(f"port={a.port} baud={a.baud} chunk={a.chunk} delay={a.delay}ms")
    log(f"files={[f[0] for f in files]}")
    log("提示: Bootloader 会先擦除整个数据区(约 60~90s), 期间不要断电\n")

    with serial.Serial(a.port, a.baud, timeout=0.2) as ser:
        time.sleep(0.5)
        sent = burn(ser, files, chunk=a.chunk, delay=a.delay / 1000.0,
                    wait_c_first=a.wait_c, limit=a.limit)

    log(f"\n发送完毕, 共 {sent} B。")
    log("请确认 Bootloader 已打印 'ALL OK'(视频 CRC / 节拍 CRC / 元数据 全部 OK)。")


if __name__ == "__main__":
    try:
        main()
    except (TimeoutError, RuntimeError, FileNotFoundError) as e:
        log(f"\n[FAIL] {e}")
        sys.exit(1)

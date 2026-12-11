#!/usr/bin/env python3
"""
安全地看一眼串口上板子在说什么(不发任何数据), 判断当前固件状态。
    python probe_serial.py COM3 [baud] [秒数]
"""
import sys
import time
import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
baud = int(sys.argv[2]) if len(sys.argv) > 2 else 921600
secs = float(sys.argv[3]) if len(sys.argv) > 3 else 3.0

print(f"probe {port} @ {baud}, {secs}s ...")
raw = bytearray()
end = time.time() + secs
# DTR/RTS 保持无效, 避免把板子复位
with serial.Serial() as ser:
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.2
    ser.dtr = False
    ser.rts = False
    ser.open()
    time.sleep(0.2)
    while time.time() < end:
        b = ser.read(256)
        if b:
            raw += b

if not raw:
    print("  (没有任何字节)")
else:
    print(f"  收到 {len(raw)} 字节:")
    text = bytes(raw).decode("ascii", "ignore").replace("\r", "")
    for line in text.split("\n"):
        line = line.strip()
        if len(line) >= 2:
            print(f"    | {line}")

    ctrl = {}
    for c in raw:
        if c < 0x20:
            ctrl[c] = ctrl.get(c, 0) + 1
    if ctrl:
        names = {0x01: "SOH", 0x04: "EOT", 0x06: "ACK", 0x15: "NAK", 0x18: "CAN", 0x43: "C"}
        print("  控制字节:", ", ".join(f"{names.get(k, hex(k))}={v}" for k, v in sorted(ctrl.items())))

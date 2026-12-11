# 重烧步骤（LED 节拍 + 按键暂停 版本）

本次改动**同时影响 FPGA 和 H750**，而且 **Flash 布局变了**，所以必须按顺序全部重烧一遍。

---

## 0. 一句话流程

```
1) 生成压缩视频:  python tools\gen_video_rle.py        <- 视频/格式变了才需要
2) 烧 FPGA bitstream   par\spi_frame_oled.jic 或 .sof   <- 这次**必须重烧**（协议变了）
3) 用 Keil 烧 H750 Bootloader                          <- Keil
4) python flash_burn.py COM3                           <- 烧 video.rle + beat_table2.bin
5) 用 Keil 烧 H750 Player                              <- Keil
6) 上电验证
```

> 本次改动：**按键从 1 个变 3 个**（快退 M15 / 暂停 N15 / 快进 E16），
> 回传从"`frame_done` 电平"改成"**MISO 状态字节轮询**"，`/video.rle` 加了帧索引。
> **FPGA、Player、Bootloader、数据 全部要重来一遍。**

---

## 1. 烧 FPGA

文件：`par\spi_frame_oled.jic`（掉电保存）或 `par\spi_frame_oled.sof`（临时测试）

- `.jic`：Programmer → Mode **JTAG** → Add File → 只留这一行（含 EP4CE6 + EPCS4 两行）→ Start
- `.sof`：Mode **JTAG** → 直接烧，断电即丢

**新增/变化的引脚**：

| 引脚 | 功能 |
|---|---|
| M15 | **快退**（短按 −3 s / 长按倒放 2x→4x） |
| N15 | **暂停**（按一下停，再按继续） |
| E16 | **快进**（短按 +3 s / 长按正放 2x→4x） |
| R9 | `spi_miso`（**不再是 `frame_done`**，改为状态字节） |
| R13/T14/R14/T15 | LED0..3 |

> **注意 R9 的语义变了**：现在 H750 每帧前发 1 字节轮询、FPGA 用 MISO 回状态；
> 接线不用改（还是 R9 ↔ PB14），但**新旧固件不能混用**。

---

## 2. 生成压缩视频（格式变了，必须重新生成）

```powershell
cd D:\PLWork\H750badapple
python tools\gen_video_rle.py
```

期望输出：

```
源  badapple.bin : 6730752 B (6573 帧)
出  video.rle    : 1081855 B  (帧数据 1055547 + 索引 26292 + 头 16)
    压缩率 15.68%，整体 16.07%，平均 160.6 B/帧
    CRC32 = 0x308610D8
自检: 顺序 6573 帧 + 索引随机 31 帧 全部一致
```

产出 `video.rle` 带帧索引（新格式），**旧的无索引版本不能用了**。

---

## 3. 烧 Bootloader

1. Keil：`Set Active Target → Bootloader` → F7 → 下载
2. 下载完**断电重上电**（板上左下角电源开关）

---

## 4. 烧数据

```powershell
python flash_burn.py COM3
```

1.08 MB / 8452 包。成功标志：

```
    [MCU] [FS] mounted
    [MCU] [BL] send file containing 'video' -> /video.rle
    [MCU] [BL]   video CRC OK (..., 1081855 B)
    [MCU] [BL]   beat  CRC OK (..., 13148 B)
    [MCU] [BL] ALL OK
```

---

## 5. 烧 Player 并验证

Keil：`Set Active Target → Player` → F7 → 下载。

串口应打印：

```
===== Bad Apple Player (6573 frames @30 fps, littlefs) =====
[PLAY] filesystem mounted
[PLAY] beat table OK (13148 B)
[PLAY] video OK (1081855 B)
[PLAY] index loaded (6573 frames)
```

然后试按键：

| 操作 | 期望日志 | 现象 |
|---|---|---|
| 短按 **E16** 快进 | `[PLAY] seek -> frame N` | 画面跳 3 秒 |
| 短按 **M15** 快退 | `[PLAY] seek -> frame N` | 画面退 3 秒 |
| 长按 **E16** | `[PLAY] speed 2x` 再 `4x` | 快放 |
| 长按 **M15** | `[PLAY] reverse play` + `speed 2x` | **倒放** |
| 松开长按键 | `[PLAY] speed 1x` | 恢复正常 |
| 按 **N15** | `[PLAY] paused` / `resumed` | 画面冻结/继续 |

---
## 6. 其它

**灯效参数**（改完只需重编 FPGA，不动 Flash）：

```verilog
// rtl/top.v 的 beat_led 例化
.LED_MODE       (1),      // 0=单灯流水 1=四灯全亮 2=VU柱状
.RAMP_MS        (33),     // 帧间亮度插值(一帧)；越小越"跳", 越大越"糊"
.PAUSE_BLINK_MS (500),    // 暂停慢闪半周期 -> 1Hz
.PAUSE_BRIGHT   (8'd64),  // 暂停指示亮度
.ERR_BLINK_MS   (250),    // 丢包快闪半周期 -> 2Hz
```

**H750 侧参数**（`App/Inc/app_config.h`）：

```c
#define FPGA_FRAME_DONE_TIMEOUT_MS  (2u * FRAME_PERIOD_MS)   // 66ms 判暂停
#define PLAYER_VERIFY_FULL          1     // 1=启动校验整片(约0.3s)
```

**离线自检**（不需要硬件）：

```powershell
python flash_burn_selftest.py     # 假串口 + 复刻接收端, 4 个用例, 逐字节比对
python tools\gen_video_rle.py     # 压缩 + 6573 帧还原校验
```

**查看板子状态**（只读不发）：

```powershell
python probe_serial.py COM3 921600 13
```

> 打开串口可能拉 DTR 复位板子一次，别在烧录中途用。

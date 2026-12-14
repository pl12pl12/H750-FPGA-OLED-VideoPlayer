# Bad Apple · FPGA + STM32H750 影绘播放器

把 Bad Apple 影绘 PV 压缩后存进 STM32H750 外挂的 16 MB QSPI Flash，
由 H750 逐帧喂给 FPGA，FPGA 驱动 128×64 的 SSD1306 OLED，
同时按音乐节拍驱动 4 颗流水呼吸灯，并支持按键暂停 / 快进 / 快退 / 倍速 / 倒放。

```
                    SPI2 (MOSI/SCK/CS)
   ┌──────────┐  ────────────────────►  ┌────────────┐  4线SPI   ┌──────────┐
   │  STM32   │                          │  FPGA      │ ────────► │ SSD1306  │
   │  H750    │  ◄────────────────────    │ EP4CE6F17  │           │ 128×64   │
   │          │   MISO (状态字节轮询)      │            │           └──────────┘
   └──────────┘                          └────────────┘
        │                                     │
        │ QSPI (4-bit)                        └──► LED0..3 (节拍灯)
        ▼                                     └──◄ 3 个按键 (快退/暂停/快进)
   ┌────────────┐
   │ BY25Q128   │  16 MB，littlefs 文件系统
   │ /video.rle │  1 081 855 B（PackBits + 帧索引）
   │ /beat.bin  │  13 148 B（每帧 亮度+相位）
   └────────────┘
```

## 目录结构

```
H750-FPGA-OLED-VideoPlayer/
├── assets/                 素材与生成物
│   ├── badapple.mp4        源视频 (128×64 帧的来源)
│   ├── badapple.bin        解出的原始帧 (6573 × 1024 B)  ← 生成物, 不入库
│   ├── video.rle           PackBits + 帧索引的压缩流     ← 生成物, 不入库
│   ├── beat_table2.bin     节拍表 (6574 × 2 B: 亮度/相位)
│   └── ba_audio.wav        提取出的音频 (18 MB)          ← 不入库
├── tools/                  PC 端生成/分析脚本
│   ├── gen_badapple.py      视频 → 1024B/帧
│   ├── gen_video_rle.py     帧 → PackBits + 索引（带自检）
│   ├── gen_beat_table2.py   音频 → 节拍表
│   ├── packbits.py          PackBits 编解码（与 MCU 端一一对应）
│   ├── analyze_video.py     冗余度/压缩方案评估
│   └── packbits_check.py    压缩率与往返校验
├── flash_burn.py            YMODEM 烧录（一条命令写两个文件）
├── flash_burn_selftest.py   烧录脚本离线自检（假串口 + 复刻接收端）
├── probe_serial.py          只读监听串口，判断板子当前状态
├── docs/
│   ├── design-led-beat-pause.md   节拍灯 + 暂停的设计大纲
│   ├── design-seek-speed.md       快进/快退/倍速/倒放的设计大纲
│   └── reflash-guide.md           完整重烧步骤与排查表
├── fpga_spi_oled/          FPGA 工程 (Quartus 17.1)
│   ├── rtl/                top / spi_frame_oled / key_debounce / key_ctl / beat_led
│   ├── par/                qsf / sdc / 编译产物(.sof .jic)
│   ├── sim/                ModelSim 自检 testbench
│   └── scripts/            build.ps1 / sim.ps1 / make_jic.ps1
├── H750_Badapple/          MCU 工程 (CubeMX 6.19 + Keil MDK, AC5)
│   ├── Core/               CubeMX 生成的外设初始化
│   ├── App/                业务代码 + littlefs
│   ├── Drivers/            HAL / CMSIS
│   └── MDK-ARM/            uvprojx（Bootloader / Player 两个 target）
└── backup/                 改造前的原始工程快照（不入库）
```

## 已实现的功能

| 功能 | 说明 |
|---|---|
| 视频播放 | 6573 帧 @ 精确 30.000 fps，循环播放 |
| 压缩存储 | PackBits 逐帧压缩，6.42 MB → 1.04 MB（6.4 倍），带帧索引 |
| 文件系统 | littlefs（4KB 块 / 256B 页），按文件名访问 `/video.rle`、`/beat.bin` |
| 完整性校验 | CRC32：烧录时写入清单，播放器启动时整片校验，不符就拒绝播放 |
| 节拍灯 | 4 路 PWM，按节拍表亮度呼吸 + 相位流水（可切四灯全亮 / VU 柱状） |
| 暂停 | 按键暂停/继续，灯效冻结，T15 慢闪提示 |
| 快进/快退 | 短按 ±3 s（±90 帧） |
| 倍速 | 长按 0.5 s → 2x，1.5 s → 4x，松开回 1x |
| 倒放 | 长按「快退」倒着取帧播放 |

## 硬件接线

| FPGA 引脚 | 方向 | 功能 |
|---|---|---|
| E1 | in | 50 MHz 时钟 |
| M16 | in | 复位（低有效） |
| R10 / R11 / R12 | in | SPI slave：CS / SCK / MOSI（来自 H750） |
| R9 | out | MISO：状态字节（**不再是 `frame_done` 电平**） |
| M15 | in | 按键：快退（短按 −3 s，长按倒放） |
| N15 | in | 按键：暂停 |
| E16 | in | 按键：快进（短按 +3 s，长按倍速） |
| R13 / T14 / R14 / T15 | out | LED0 / LED1 / LED2 / LED3（高电平点亮） |
| F3 / G1 / G2 / J2 / J1 | out | OLED：CS / RST / DC / CLK / DAT |

H750 侧：PB13/15 = SPI2 SCK/MOSI，PB12 = 软件片选，PB14 = SPI2 MISO，
QD11~13 + PE2 + PB2 + PB6 = QSPI，PA9/PA10 = USART1（921600，烧录与日志）。

## 快速上手

### 1. 编译 FPGA

```powershell
cd fpga_spi_oled
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1     # map→fit→asm→sta
powershell -ExecutionPolicy Bypass -File .\scripts\sim.ps1       # ModelSim 自检
powershell -ExecutionPolicy Bypass -File .\scripts\make_jic.ps1  # 生成 EPCS4 烧录文件
```

产物：`par\spi_frame_oled.sof`（临时）、`par\spi_frame_oled.jic`（掉电保存）。

### 2. 生成数据

```powershell
python tools\gen_video_rle.py      # assets/badapple.bin → assets/video.rle（带索引，自检）
```

`assets/badapple.bin` 若不存在，先 `python tools\gen_badapple.py`（需要 opencv）。
`assets/beat_table2.bin` 由 `tools\gen_beat_table2.py` 从 `ba_audio.wav` 生成，
音频可用 `ffmpeg -i assets\badapple.mp4 -ac 1 -ar 44100 assets\ba_audio.wav` 提取。

### 3. 烧录（顺序很重要）

```
① Quartus Programmer (Mode = JTAG) 烧 par\spi_frame_oled.jic   ← 掉电保存
② Keil：Target = Bootloader，下载
③ python flash_burn.py COM3                                    ← 烧 video.rle + beat_table2.bin
④ Keil：Target = Player，下载
```

③ 必须看到 Bootloader 打印 `[BL] ALL OK` 才算成功。
详细步骤、期望日志、失败排查见 [docs/reflash-guide.md](docs/reflash-guide.md)。

## 关键设计

**帧包格式（一次 SPI 事务）**

```
[0..1023] 视频（8 页 × 128 列，1bpp，MSB 在上）
[1024]    亮度 0..255 → LED PWM
[1025]    相位 0..3   → 点亮的 LED
```

**状态轮询**：每帧前 H750 发 1 字节，FPGA 在 MISO 回状态字节：

```
[7] overrun  [6:5] speed  [4] rev  [3] evt_rw  [2] evt_ff  [1] paused  [0] ready
```

**为什么压缩 + 索引**：原始 6.42 MB 太大、烧录慢；PackBits 逐帧压缩到 1.04 MB（6.4 倍）。
带索引后可以按帧号随机取帧，于是「正放 / 倒放 / 跳转」共用同一套逻辑。

**为什么 littlefs 而不是 FatFS**：littlefs 的块/页粒度正好对上 NOR 的 4KB 擦除 / 256B 页编程，
不需要 512B 扇区仿真；还自带掉电安全与磨损均衡，且不用 CubeMX 重新生成工程。

**双缓冲（FPGA）**：写缓冲与刷缓冲结构上永不同一，不会撕裂；刷屏期间可继续收下一帧。

**精确节流**：`1000/30` 用分数累加（33,33,34 交替），1x 播放精确 30.000 fps。

## 版本与工具链

| 项 | 版本 |
|---|---|
| FPGA | EP4CE6F17C8（Cyclone IV E），Quartus Prime 17.1 Standard |
| MCU | STM32H750VBT6，CubeMX 6.19，Keil MDK + ARM Compiler 5.06 |
| 文件系统 | littlefs 2.11（`H750_Badapple/App/littlefs/`，BSD-3-Clause） |
| 仿真 | ModelSim Intel FPGA Edition 10.5b |
| PC 脚本 | Python 3.14 + pyserial |

## 常见问题

| 现象 | 原因 / 处理 |
|---|---|
| 上电不跑，烧了 jic 也没用 | EPCS4 需要 MSEL[2:0]=010 才会自加载；JIC 报 `Flash Loader IP not loaded` 时先降 TCK，或改用 AS 口 + `.pof` |
| Quartus 命令行报 `Internal Error ... atcl_tcl.cpp` | 环境里 `HOME` 为空，或 Quartus GUI 正开着抢工程；脚本已自动设 `HOME`，关掉 GUI 再编译 |
| 烧录卡在「等 'C'」 | 板子还跑着 Player（不响应 YMODEM），先烧 Bootloader 并断电重上电 |
| 播放器打印 `flash not programmed` / CRC mismatch | Flash 里没有合法数据，重走烧录流程（Player 故意不自动格式化） |
| 灯不亮或常亮 | 见 `fpga_spi_oled/README.md` 的 LED 引脚说明（高电平点亮；R14/T14 与旧工程对调） |

## 已知限制

- 视频是 1bpp 128×64，快速运动时观感偏「顿」，这是分辨率和帧率决定的
- 4x 倍速时每帧只有 8.3 ms 预算（实际开销约 1.1 ms），不建议再往上加
- littlefs 里替换视频文件属于「复制-改写」，峰值占用约为文件大小的 2 倍（当前 1 MB，余量充足）
- 音频不参与播放：节拍表是离线从音频分析出来的，板子上没有音频输出

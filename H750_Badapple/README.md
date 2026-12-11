# H750 Badapple 播放器（STM32H750VBT6）

把 `badapple.bin` 烧进 QSPI Flash，再按帧经 SPI2 DMA 推给 FPGA，由 FPGA 刷到 SSD1306 OLED。

工程用 **STM32CubeMX 生成 + Keil MDK** 构建，只有 **两个编译目标**：

- **Bootloader**：串口 YMODEM 把 `badapple.bin` 写进 QSPI Flash
- **Player**：从 QSPI Flash 读帧，SPI2 TX DMA 推给 FPGA，30fps 循环播放

原来 `main.c` 里那些测试模式（单帧、SPI 回环、Flash ID、Quad dummy 扫描、XIP 校验）已删除。

---

## 1. 两个编译目标（Keil Target）

| Target | Define | 作用 | 用到的外设 |
|---|---|---|---|
| **Bootloader** | `APP_TARGET_BOOTLOADER` | 串口 YMODEM 烧录 | USART1、QUADSPI |
| **Player** | `APP_TARGET_PLAYER` | 取帧 + SPI2 DMA 推送播放 | USART1、QUADSPI、SPI2+DMA、GPIO |

在 Keil 里 **Project → Set Active Target → Bootloader / Player** 切换，或
`Project → Batch Build` 一次编出两个；产物分别在
`MDK-ARM/H750_Bootloader/H750_Bootloader.hex` 与 `MDK-ARM/H750_Player/H750_Player.hex`。

**使用顺序**：先烧 Bootloader，用串口把 bin 灌进 Flash；再烧 Player 播放。
两者都位于片内 Flash `0x08000000`，同一时刻只有一个在运行。

## 2. 目录结构

```
Core/                        CubeMX 生成，除 USER CODE 段外不要手改
  Src/main.c                 只做 MPU/时钟/外设初始化，然后调 app_main()
App/
  Inc/
    app_config.h             编译目标校验、画面格式、超时参数
    app_main.h
    log.h                    USART1 阻塞式日志
    nor_flash.h              QSPI NOR Flash 驱动（0x05/0x06/0x20/0x02/0x03）
    ymodem.h                 YMODEM-128 接收（CRC16）
    bootloader.h             串口烧录流程
    fpga_link.h              SPI2 传输 + CS + frame_done 握手
    video_player.h           播放主循环
  Src/
    app_main.c               按编译目标分派
    log.c
    nor_flash.c
    ymodem.c
    bootloader.c
    fpga_link.c
    video_player.c
MDK-ARM/
  H750_Badapple.uvprojx      两个 target 的工程文件
  build_cli.ps1              UV4 需要管理员权限时的命令行编译脚本
```

`main.c` 现在只剩 CubeMX 骨架 + 一句 `app_main()`。CubeMX 重新生成代码时
`App/` 不受影响，`main.c` 的 USER CODE 段也会保留。

## 3. 引脚

| 功能 | 引脚 | 说明 |
|---|---|---|
| USART1 TX / RX | PA9 / PA10 | 921600 8N1，YMODEM 与日志共用 |
| QSPI CLK / NCS | PB2 / PB6 | 外接 NOR Flash |
| QSPI IO0..IO3 | PD11 / PD12 / PD13 / PE2 | BK1 |
| SPI2 SCK / MOSI | PB13 / PB15 | → FPGA |
| SPI2 CS | PB12 | 软件片选，低有效 |
| frame_done | PB14 | 从 SPI2_MISO 重配为 GPIO 输入，读 FPGA 握手 |

> SPI2 时钟 = PLL1Q(160MHz) / 16 = **10 MHz**，满足 FPGA 侧 SCK ≤ 12.5 MHz 的约束。

## 4. 帧格式与时序

- 画面 128×64、1bpp，**1024 字节/帧**，共 **6573 帧**（原始 `badapple.bin` = 6.42 MB）
- 播放 30 fps，每帧 33 ms
- **存储用 PackBits 压缩**：`badapple.bin` → `video.rle`，**1 055 547 B（15.68%，6.4 倍）**，
  平均 160.6 B/帧；逐帧独立压缩，帧与帧直接拼接、**无长度前缀**，解码到满 1024 字节就换下一帧
- **每包 1026 字节**：`[1024 视频][1 亮度][1 相位]`，节拍字节来自 `/beat.bin`
- 节拍表 `/beat.bin`（13 148 B = 6574 项 × 2 B）开机**整表读进 RAM**（`s_beat[13148]`）
- **双缓冲 + 预取**：第 N 帧发完后立刻把第 N+1 帧解出来（解码 + 节拍）装进另一块缓冲
- **暂停**：FPGA 把 `frame_done` 拉低并保持，本端等待 66 ms 超时 → 判定暂停 →
  停止发帧、不再空转打日志；`frame_done` 变高后打印 `resumed` 并重置帧起始时间（不追补）

## 5. 存储：littlefs（v2.11）

QSPI Flash 交给 **littlefs** 管理，文件按名字访问：

| 文件 | 内容 | 大小 |
|---|---|---|
| `/video.rle` | PackBits 压缩帧流 | 1 055 547 B |
| `/beat.bin` | 节拍表（亮度, 相位） | 13 148 B |
| `/manifest.bin` | magic/version/帧数/两个 CRC32 | 32 B |

**配置**（`fs_port.h`）：block 4096 / prog 256 / read 256（正好是 NOR 的擦除与页编程粒度，
不需要像 FatFS 那样把 4 KB 物理扇区伪装成 512 B 逻辑扇区），
block_count 4096（16 MB），cache 512，lookahead 512，block_cycles 500（磨损均衡）。
**全部静态缓冲，`LFS_NO_MALLOC`，不依赖 malloc**（本工程堆只有 2 KB）。

- **Bootloader**：`fs_mount(true)`（失败才格式化）→ 按 YMODEM **文件名路由**：
  名字含 `video` → `/video.rle`，含 `beat` → `/beat.bin` → 写 `/manifest.bin` →
  **回读两个文件重算 CRC32 比对**。
- **Player**：`fs_mount(false)` —— **挂载失败绝不格式化**（避免一挂载失败就把数据抹掉），
  然后校验 manifest + 节拍 CRC + 视频 CRC；任一不符就打印原因并停止播放。

CRC32 用 16 项半字节查表（64 字节常量），已用标准向量 `"123456789" → 0xCBF43926`
和 200 组随机数据与逐位实现比对，结果完全一致。

> **为什么用 littlefs 而不是 FatFS**：littlefs 原生按 4 KB 块 + 256 B 页工作，
> 掉电安全（copy-on-write + 双元数据块）、自带磨损均衡，且不用 CubeMX 重新生成工程；
> FatFS 需要 512 B 扇区仿真（每写一次都要「读-改-擦-写」4 KB），也不带掉电保护和磨损均衡。

## 6. 构建

**Keil GUI**：打开 `MDK-ARM/H750_Badapple.uvprojx`，选 target，F7 编译
（需要 ARM Compiler 5.06，工程按 AC5 配置，`uAC6=0`）。

> **工程结构约定（很重要）**
> uVision 的模型是「分组和文件列表属于整个工程，两个 target 共用同一棵树」，
> target 之间只靠文件选项里的 **Include in Target Build** 区分。
> 所以两个 target 的分组**结构完全一致**，`App` 组里放全部 7 个模块：
> Bootloader 编 `app_main/log/nor_flash/bootloader/ymodem`，
> Player 编 `app_main/log/nor_flash/fpga_link/video_player`，不属于本 target 的
> 用 `IncludeInBuild=0` 排除。
> **不要给两个 target 写不同的分组**——uVision 一打开就会把它们合并，
> 同一个 `.c` 会被编译两次（`app_main.o` + `app_main_1.o`），链接报 L6200E。

**命令行**（`UV4.exe` 带管理员权限清单，普通用户无法 `-b`，脚本改用 armcc/armlink）：

```powershell
powershell -ExecutionPolicy Bypass -File .\MDK-ARM\build_cli.ps1 -Target Bootloader
powershell -ExecutionPolicy Bypass -File .\MDK-ARM\build_cli.ps1 -Target Player
```

脚本**从 uvprojx 里读取该 target 的源文件列表**（遵守 `IncludeInBuild=0`），
还会检查同一 target 内是否有重名源文件——也就是 uVision 会产生 `_1.o` 的那种情况。

当前实测体积（AC5 `-O1`）：

| Target | Code+RO | RW+ZI |
|---|---|---|
| Bootloader | 56.7 kB | 1.7 kB |
| Player | 56.6 kB | 3.8 kB |

## 6. 烧录数据（视频 + 节拍表）

用根目录的 `flash_burn.py`，一条命令烧两个文件（电脑端 YMODEM 发送器）：

```powershell
cd D:\PLWork\H750badapple
python flash_burn.py COM3                 # 默认 921600
python flash_burn.py COM3 921600 --chunk 8 --delay 2   # 丢包时用更稳的参数
```

流程：等 `'C'` → 发 `badapple.bin` → 等第二个 `'C'` → 发 `beat_table2.bin` →
Bootloader 写元数据头并**整片回读 CRC32 校验**。

必须看到 `[BL] ALL OK`。若只看到 `[YM] DONE`，说明数据发完了但校验没过。

`python flash_burn_selftest.py` 可在无硬件情况下自检脚本（假串口 + 复刻接收端）。

## 7. 注意事项

- **帧缓冲位于 `0x24000000`（AXI SRAM）**：DMA1 访问不到 DTCM(`0x20000000`)。
  Keil 默认 scatter 已把它放进 `RW_IRAM2`，改动内存布局后要复查 `Player.map`
- **D-cache 目前是关闭的**（`HAL_Init` 不会开启）。一旦有人加 `SCB_EnableDCache()`，
  DMA 会读到还留在 cache 里的旧数据。`fpga_link_send_frame_dma()` 里已做保护：
  运行期检查 `SCB->CCR` 的 DC 位，开启时先 `SCB_CleanDCache_by_Addr` 再起 DMA，
  缓冲区也按 32 字节对齐（`__ALIGNED(32)`）
- **SPI 异常可恢复**：超时或错误回调后都会调用 `HAL_SPI_Abort()` 把 `hspi2.State`
  复位回 READY；否则一次干扰就会让后续每次 `HAL_SPI_Transmit_DMA` 返回 HAL_BUSY，
  播放永久卡死
- `MX_GPIO_Init` 把 SPI2_CS 初始化为低电平，`app_main()` 里会立刻拉高；
  更彻底的做法是在 CubeMX 里把该引脚初始电平改成 High
- 日志与 YMODEM 共用一个串口：Bootloader 模式只打印少量几行，避免干扰上位机
- QSPI Flash 只做间接读，不进入内存映射（进入后 HAL 的间接命令会挂死）

## 8. 改造前的备份

原始工程（全部逻辑写在一个 `main.c`、用 `APP_MODE` 宏切换 8 种模式）整份保存在同级目录
`H750_Badapple_backup_20261210_1101/`，含原 `main.c`、`.uvprojx`、`.uvoptx` 以及旧
`H750_Badapple.hex/.axf/.map`，需要回退或找回被删掉的测试代码时直接拷回即可。

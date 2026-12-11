# FPGA SPI → SSD1306 OLED（Bad Apple 播放端）

H750(SPI Master) --SPI--> **FPGA(SPI Slave, EP4CE6F17C8)** --4线SPI--> SSD1306 128x64。
FPGA 收一帧 1024 字节，把画面旋转 180° 后整帧刷到 OLED，用 `frame_done` 与主控握手。

---

## 1. 目录

```
rtl/   top.v            顶层：引脚与参数
       spi_frame_oled.v SPI 接收 + 双缓冲 + SSD1306 控制器
sim/   tb_spi_frame.v   自检 testbench（ModelSim）
par/   spi_frame_oled.qsf / .qpf / .sdc   Quartus 工程与约束
scripts/ build.ps1, sim.ps1               编译 / 仿真脚本
backup_20261209_1607/                     修改前的原始工程（含旧 .sof）
```

## 2. 接口与语义

| 信号 | 引脚 | 方向 | 说明 |
|---|---|---|---|
| sys_clk | E1 | in | 50 MHz |
| rst_n_in | M16 | in | 低有效复位，内部同步释放 + 上电复位 |
| spi_cs_n | R10 | in | SPI 片选，低有效 |
| spi_sck | R11 | in | SPI 时钟（Mode0），**≤ sys_clk/4（50 MHz 下 12.5 MHz）** |
| spi_mosi | R12 | in | 主机→FPGA |
| key_n | **M15** | in | 按键，低有效（板上 10K 上拉）：按一下暂停，再按一下继续 |
| frame_done | R9 | out | 1 = 可发下一包；**0 = 忙 或 已暂停** |
| led[0] | **R13** | out | 节拍灯，高电平点亮 |
| led[1] | **T14** | out | 同上（注意旧工程 T14 是 led_off[2]，**与 R14 对调**） |
| led[2] | **R14** | out | 同上 |
| led[3] | **T15** | out | 同上；**暂停时单独慢闪** |
| oled_* | F3/G1/G2/J2/J1 | out | SSD1306 四线 SPI，SCLK ≈ 8.3 MHz |

> **`frame_done` 语义**：= “有空闲缓冲 且 未暂停”。
> 30 fps 下 FPGA 刷一帧只要 ~1.05 ms，所以稳态时它几乎恒为 1；
> 因此主控可以用“**持续 66 ms 为 0**”可靠地判定为暂停（而不是“忙”）。
> 暂停时恒为 0，H750 等不到就停止发帧。

### 包格式（一包 = 一次 CS 事务）

```
byte[0..1023]   视频（与 badapple.bin 一致，1024 字节 = 8 页 x 128 列，1bpp，MSB 在上）
byte[1024]      亮度 0..255  → LED PWM 占空比
byte[1025]      相位 0..3    → 当前点亮的 LED 编号
```

收满 1024 字节即认为视频帧完成（翻转 `wr_buf`），再收 2 字节节拍摄入独立的寄存器。
**只发 1024 字节的老格式仍然可用**：节拍值保持不变，不会报错。

### 180° 旋转

在**写入侧**完成：地址 `{page,col}` → `{7-page, 127-col}`，同时字节内 bit 反转。
读侧因此退化为顺序流（SSD1306 自带列自增），不再需要读地址运算。
初始化命令里的 `0xC8`/`0xA1` 仍然保留（那是 OLED 玻璃本身的扫描方向），两者叠加得到 180°。

## 3. 关键实现

- **乒乓双缓冲**：`wr_buf`（写）/ `active_buf`（刷）。开刷时 `active_buf <= ~wr_buf`，结构上保证
  “写的块”≠“刷的块”，实测无撕裂；且允许收发重叠。
- **同步器**：`spi_sck / spi_cs_n / spi_mosi` 均 3 级同步，**边沿检测用第 2/3 级**（第 1 级只隔离亚稳态）。
- **复位**：上电计数 + 2 级同步释放，`por_cnt` 走满 65535 拍（≈1.3 ms）后才释放内部复位。
- **OLED 时序**：`SCK_HZ` 参数化分频，实测 tCYC = 120 ns、tDSW/tDHW = 60 ns
  （SSD1306 要求 tCYC ≥ 100 ns、tDSW/tDHW ≥ 15 ns）。
- **开显示推迟**：0xAF 在第一帧到达时才发，避免上电显示未初始化 RAM。
- **初始化命令表**：`function ssd1306_cmd()` 纯组合，不再用 `always @(posedge rst_n)` 当时钟。

### 按键与暂停（`key_debounce.v` + `spi_frame_oled.v`）

- 2 级同步 → 20 ms 电平消抖 → 下降沿单脉冲（长按不重复触发）
- 暂停时：
  1. 正在显示的那一帧**照常刷完**，不会停在半屏
  2. 已收满但尚未开始显示的帧**先挂起**（恢复后继续显示，不丢画面）
  3. 正在接收（CS 已拉低但未满 1024 字节）的包**整包丢弃**
  4. `frame_done` 恒为 0
  5. 灯效冻结，只有 LED3 慢闪

### 灯效（`beat_led.v`）

```
亮度(0..255) ──> 目标值 ──[每帧 33ms 线性插值]──> 8 位 PWM 占空比 (195 kHz)
相位(0..3)   ──> 只有对应那一路点亮，其余熄灭
```

- 相位变化时**不做插值**，直接跳到新亮度（表里强拍本来就是峰值，直接闪才是对的）
- 同一相位内亮度在一帧内平滑过渡，避免 33 ms 一档的台阶感
- 暂停：LED0~2 灭，LED3 以 1 Hz、亮度 64/255 慢闪
- 丢包（`overrun`）：4 路齐闪 2 Hz，保持约 1 s，便于发现数据链路问题

## 4. 参数

`rtl/top.v` 顶部两个参数，改这里即可，不要改内部常数：

```verilog
parameter integer CLK_HZ = 50_000_000;   // sys_clk 实际频率
parameter integer SCK_HZ = 8_000_000;    // OLED SCLK 目标频率（SSD1306 ≤ 10 MHz）
```

灯效参数在 `top.v` 的 `beat_led` 例化处（`RAMP_MS` / `PAUSE_BLINK_MS` /
`PAUSE_BRIGHT` / `ERR_BLINK_MS`），改完只需重编 FPGA，**不用动 H750**。

换晶振 / 换屏只改 `CLK_HZ` / `SCK_HZ`；`HALF/RST_CYCLES` 全部由它们推导。

## 5. 编译 / 仿真

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1   # map → fit → asm → sta
powershell -ExecutionPolicy Bypass -File .\scripts\sim.ps1     # ModelSim 自检，打印 PASS/FAIL
```

（`build.ps1 -Clean` 会先删 `par/db`、`par/incremental_db` 再全流程重编。）

> 本机脚本额外设置了 `HOME=$env:USERPROFILE`：Quartus 17.1 在本环境若 `HOME` 为空，
> TCL 会崩在 `atcl_package_require`（`Internal Error ... atcl_tcl.cpp`），这是环境问题不是设计问题。

## 6. 验证结果（2026-12-10，EP4CE6F17C8，Quartus 17.1）

| 项 | 结果 |
|---|---|
| 综合 / 布局布线 / bitstream | 0 error |
| Setup slack（85℃） | **+12.480 ns** |
| Hold slack | +0.452 ns |
| Recovery / Removal | +15.32 / +3.50 ns |
| TNS | 0.000 |
| 资源 | 613 LE（10%）、349 reg、2 个 M9K（6%）、16 pin |
| 仿真 | **TB PASS** |

仿真覆盖：1026 字节包、节拍字节锁存（亮度不参与 bit 反转）、LED PWM 占空比
（200/255 → 实测 201/256）、暂停时 `frame_done=0` 且 LED0~2 灭、暂停期间的包被整包丢弃、
恢复后正常收包、1025 字节（只带亮度）与 1024 字节（老格式）兼容。

`frame_buf` 被推断为 Simple Dual Port M9K（地址寄存器 + 输出不寄存 → 读延迟 1 拍，
与 RTL 的 `fb_rd_data <= frame_buf[...]` 一致，仿真与硬件时序对齐）。

## 7. 关于 LED 引脚（重要，踩过坑）

板上的 4 个用户 LED **高电平点亮**，现在由 `led[3:0]` 端口显式驱动，
引脚顺序 `R13/T14/R14/T15`（与参考例程 `key_led` 一致）。

**不要改成让 Quartus 自动处理未用引脚。** 曾试过在 QSF 里写：

```tcl
set_global_assignment -name RESERVE_ALL_UNUSED_PINS "AS OUTPUT DRIVING GROUND"
```

Quartus 17.1 对这个工程**静默忽略**了它（没有任何 “ignored assignment” 提示），
最终退化成 `RESERVED_INPUT_WITH_WEAK_PULLUP` —— 引脚被弱上拉到 3.3 V，
于是 LED 全部常亮。Fitter 报告里可以直接看到证据：

```
; R13 ; ... ; RESERVED_INPUT_WITH_WEAK_PULLUP ;   ← 错误状态
; R13 ; ... ; led[0] ; output ; 3.3-V LVTTL ;     ← 正确状态
```

另外 **M15 不支持内部弱上拉**（`key_n` 一开始设了 `WEAK_PULL_UP_RESISTOR` 会报
`Error 169057`），板上已有外部 10K 上拉，所以 QSF 里不要给它设。

## 8. 已知项 / 后续可做

- 综合报 `Warning (276027) Inferred dual-clock RAM`：两个端口实际是同一个 `clk`，
  这是 Quartus 从“读写分处两个 always 块”推断出来的告警；读写块由 `wr_buf/active_buf` 保证永不同址，
  因此 read-during-write 不会发生。要彻底消掉可改用手工例化的 `altsyncram`。
- `Warning (15714) incomplete I/O assignments`、`169177`（Cyclone IV 3.3 V I/O 的 AN447 限制）为器件特性相关，
  不影响功能。
- 门级后仿（`.vo` + `cycloneive_atoms.v`）尚未做；如需最强把握，可用 `quartus_eda --simulation` 生成后仿网表再跑一遍。
- 仍是 1 bpp 固定 128x64。若以后上 128x128 或灰阶，现在的“单缓冲 1024 B + 单 bit valid”结构需要重做。

//==============================================================================
// Bad Apple OLED - FPGA (top)
//   H750 --SPI--> FPGA --4线SPI--> SSD1306
//
//   按键 (板上 4 个，全部用上):
//     M15 = 快退  (短按 -3s / 长按倒放 2x->4x)
//     N15 = 暂停  (按一下暂停/继续)
//     E16 = 快进  (短按 +3s / 长按正放 2x->4x)
//
//   R9 = MISO: 主机每帧前发 1 字节轮询, FPGA 回一个状态字节:
//     [7] overrun [6:5] speed [4] rev [3] evt_rw [2] evt_ff [1] paused [0] ready
//
//   R13/T14/R14/T15 = LED0..3 节拍灯
//==============================================================================
`timescale 1ns / 1ps

module top #(
    parameter integer CLK_HZ = 50_000_000,   // sys_clk 实际频率
    parameter integer SCK_HZ = 8_000_000     // OLED SCLK 目标频率 (SSD1306 <= 10MHz)
)(
    input  wire sys_clk,      // PIN_E1  50MHz
    input  wire rst_n_in,     // PIN_M16 复位, 低有效

    //---- SPI slave, 来自 H750 ----
    input  wire spi_cs_n,     // PIN_R10
    input  wire spi_sck,      // PIN_R11
    input  wire spi_mosi,     // PIN_R12
    output wire spi_miso,     // PIN_R9  (状态字节, 轮询事务里才输出)

    //---- 按键: 低有效, 板上 10K 上拉 ----
    input  wire key_rw_n,     // PIN_M15 快退
    input  wire key_pause_n,  // PIN_N15 暂停
    input  wire key_ff_n,     // PIN_E16 快进

    //---- 节拍灯 ----
    output wire [3:0] led,    // R13/T14/R14/T15 = LED0..3, 高电平点亮

    //---- OLED ----
    output wire oled_csn,     // PIN_F3
    output wire oled_rst,     // PIN_G1
    output wire oled_dcn,     // PIN_G2
    output wire oled_clk,     // PIN_J2
    output wire oled_dat      // PIN_J1
);

    wire [7:0] beat_bright;
    wire [1:0] beat_phase;
    wire       beat_valid;
    wire       beat_overrun;

    wire       paused;
    wire [1:0] speed;
    wire       rev;
    wire       evt_ff;
    wire       evt_rw;
    wire       evt_ack;

    //==================== 按键控制 ====================
    key_ctl #(
        .CLK_HZ       (CLK_HZ),
        .SHORT_MAX_MS (500),
        .SPEED_2X_MS  (500),
        .SPEED_4X_MS  (1500)
    ) u_key_ctl (
        .clk         (sys_clk),
        .rst_n       (rst_n_in),
        .key_rw_n    (key_rw_n),
        .key_pause_n (key_pause_n),
        .key_ff_n    (key_ff_n),
        .evt_ack     (evt_ack),
        .paused      (paused),
        .speed       (speed),
        .rev         (rev),
        .evt_ff      (evt_ff),
        .evt_rw      (evt_rw)
    );

    //==================== SPI 接收 + OLED ====================
    spi_frame_oled #(
        .CLK_HZ (CLK_HZ),
        .SCK_HZ (SCK_HZ)
    ) u_spi_oled (
        .clk          (sys_clk),
        .rst_n        (rst_n_in),
        .spi_cs_n     (spi_cs_n),
        .spi_sck      (spi_sck),
        .spi_mosi     (spi_mosi),
        .spi_miso     (spi_miso),
        .stat_paused  (paused),
        .stat_speed   (speed),
        .stat_rev     (rev),
        .stat_evt_ff  (evt_ff),
        .stat_evt_rw  (evt_rw),
        .evt_ack      (evt_ack),
        .frame_done   (),
        .beat_bright  (beat_bright),
        .beat_phase   (beat_phase),
        .beat_valid   (beat_valid),
        .beat_overrun (beat_overrun),
        .oled_csn     (oled_csn),
        .oled_rst     (oled_rst),
        .oled_dcn     (oled_dcn),
        .oled_clk     (oled_clk),
        .oled_dat     (oled_dat)
    );

    //==================== 节拍灯 ====================
    /* LED_MODE: 0=单灯流水  1=四灯全亮  2=VU柱状 (改这里重编 FPGA 即可) */
    beat_led #(
        .CLK_HZ         (CLK_HZ),
        .RAMP_MS        (33),
        .PAUSE_BLINK_MS (500),
        .PAUSE_BRIGHT   (8'd64),
        .ERR_BLINK_MS   (250),
        .LED_MODE       (1)
    ) u_beat_led (
        .clk         (sys_clk),
        .rst_n       (rst_n_in),
        .beat_bright (beat_bright),
        .beat_phase  (beat_phase),
        .beat_valid  (beat_valid),
        .paused      (paused),
        .overrun     (beat_overrun),
        .led         (led)
    );

endmodule

//==============================================================================
// SPI slave: 收一包 (1024 字节视频 + 2 字节节拍), 刷到 SSD1306 128x64
//   H750(SPI Master) --SPI Mode0--> FPGA(Slave) --4线SPI--> SSD1306
//
// 包格式 (一次 CS 事务 = 一包):
//   byte[0..1023]  视频数据, 与 badapple.bin 一致 (8 页 x 128 列, 1bpp, MSB 在上)
//   byte[1024]     亮度 0..255  -> PWM 占空比 (为灯效提供, 本模块原样输出)
//   byte[1025]     相位 0..3    -> 当前点亮的 LED 编号
//   只发 1024 字节也能工作: 节拍值保持不变
//
// 时钟/时序
//   sys_clk = CLK_HZ (默认 50MHz)
//   OLED SCLK ~= CLK_HZ/(2*HALF) ~= 7.1MHz  (SSD1306 上限 10MHz)
//   SPI slave 采样: 3 级同步器 + 第2/3级做边沿检测
//     -> 要求 SCK 高/低各 >= 2 个 sys_clk, 即 SCK <= CLK_HZ/4
//
// 双缓冲(ping-pong): 写块与刷块结构上永不同一, 不撕裂, 且允许收发重叠
// 180° 旋转在写入侧完成: 地址镜像 + 字节内 bit 反转
//
// 暂停(paused, 来自按键):
//   - frame_done 恒为 0, 告诉 H750 "别发了"
//   - 已收满但还没显示的帧先挂起(恢复后再显示), 不会丢画面
//   - 已经处于显示中的那一帧照常刷完, 不会停在半屏
//==============================================================================
`timescale 1ns / 1ps

module spi_frame_oled #(
    parameter integer CLK_HZ = 50000000,
    parameter integer SCK_HZ = 8000000
)(
    input  wire clk,
    input  wire rst_n,        // 外部复位, 低有效; 内部再同步释放 + 上电复位

    //---- H750 SPI slave 接口 ----
    input  wire spi_cs_n,
    input  wire spi_sck,
    input  wire spi_mosi,

    //---- 按键状态 (来自 key_ctl, 拼成状态字节给主机) ----
    input  wire       stat_paused,
    input  wire [1:0] stat_speed,
    input  wire       stat_rev,
    input  wire       stat_evt_ff,
    input  wire       stat_evt_rw,
    output reg        evt_ack,      // 状态被读走后清除事件锁存

    //---- 握手 / 节拍输出 ----
    output reg  frame_done,   // 保留: 1 = 可接收下一帧
    output reg  [7:0] beat_bright,
    output reg  [1:0] beat_phase,
    output reg        beat_valid,
    output wire       beat_overrun,

    //---- MISO: 只在轮询事务里输出状态字节 ----
    output reg        spi_miso,

    //---- OLED ----
    output reg  oled_csn,
    output reg  oled_rst,
    output reg  oled_dcn,
    output reg  oled_clk,
    output reg  oled_dat
);

    localparam integer PAGES       = 8;
    localparam integer COLS        = 128;
    localparam integer FRAME_BYTES = PAGES * COLS;              // 1024
    localparam integer BEAT_BYTES  = 2;
    localparam integer PKT_BYTES   = FRAME_BYTES + BEAT_BYTES;  // 1026

    /* 用定宽常量, 避免 “32位常量赋给24/16位寄存器” 的截断警告 */
    localparam integer   HALF_I     = CLK_HZ / (2 * SCK_HZ);   // SCLK 半周期拍数
    localparam integer   RST_I      = CLK_HZ / 1000;           // 1ms
    localparam integer   ERR_I      = CLK_HZ;                  // 丢包提示保持 1s
    localparam [15:0]    HALF        = HALF_I[15:0];
    localparam [23:0]    RST_CYCLES  = RST_I[23:0];
    localparam [25:0]    ERR_CYCLES  = ERR_I[25:0];
    localparam integer N_CMD       = 22;                       // 初始化命令条数(0xAF 单独发)

    localparam HIGH = 1'b1, LOW = 1'b0;
    localparam DATA = 1'b1, CMD  = 1'b0;

    localparam [3:0]
        S_IDLE    = 4'd0,
        S_INIT    = 4'd1,
        S_WAIT    = 4'd2,
        S_SETPAGE = 4'd3,
        S_SETLO   = 4'd4,
        S_SETHI   = 4'd5,
        S_RD      = 4'd6,
        S_RD2     = 4'd7,
        S_TXSTART = 4'd8,
        S_TX      = 4'd9,
        S_TXEND   = 4'd10,
        S_NEXTCOL = 4'd11,
        S_DELAY   = 4'd12;

    //==================== 复位: 上电复位 + 同步释放 ====================
    reg [15:0] por_cnt;
    reg        por_done;
    reg [1:0]  rst_sync;
    wire       rst_n_i;

    always @(posedge clk) begin
        if (por_cnt != 16'hFFFF) begin
            por_cnt  <= por_cnt + 16'd1;
            por_done <= 1'b0;
        end else begin
            por_done <= 1'b1;
        end
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) rst_sync <= 2'b00;
        else        rst_sync <= {rst_sync[0], por_done};
    end
    assign rst_n_i = rst_sync[1];

    //==================== SPI 输入同步 + 边沿检测 ====================
    /* 第1级只负责隔离亚稳态, 边沿检测用第2/3级 */
    reg [2:0] sck_s, cs_s;
    reg [1:0] mosi_s;

    always @(posedge clk) begin
        sck_s  <= {sck_s[1:0], spi_sck};
        cs_s   <= {cs_s[1:0],  spi_cs_n};
        mosi_s <= {mosi_s[0],  spi_mosi};
    end

    wire sck_rise = (sck_s[2:1] == 2'b01);
    wire sck_fall = (sck_s[2:1] == 2'b10);
    wire cs_fall  = (cs_s[2:1]  == 2'b10);
    wire cs_rise  = (cs_s[2:1]  == 2'b01);
    wire cs_low   = ~cs_s[2];
    wire mosi_bit = mosi_s[1];   // 上升沿前一拍采到的 MOSI (Mode0 下即建立时间点)

    //==================== 帧缓冲 / 乒乓指针 ====================
    /* synthesis ramstyle = "M9K" */
    reg [7:0] frame_buf [0:2*FRAME_BYTES-1];   // 0..1023 = buf0, 1024..2047 = buf1

    reg        wr_buf;      // 接收端当前写哪块
    reg        rx_run;      // 本次 CS 事务是否真的接收(缓冲满/暂停时丢弃)
    reg        overrun;     // 发生过丢包(粘住, 直到下一次正常接收)
    reg [10:0] rx_cnt;      // 包内字节计数 0..1025
    reg [7:0]  spi_shift;
    reg [2:0]  bit_cnt;

    reg        busy;        // 正在刷屏
    reg        active_buf;  // 正在刷的块
    reg        rd_buf;      // 显示端已消费到哪一块(与 wr_buf 比较得到"待显示")

    wire pending = (wr_buf != rd_buf);                     // 有整帧待显示
    wire rx_free = (!busy) || (wr_buf != active_buf);      // 写入目标 != 正在显示的块

    /* 写入侧做 180°: 地址镜像 + 字节内 bit 反转 */
    wire [7:0]  rx_byte = {spi_shift[6:0], mosi_bit};
    wire [7:0]  rx_flip = {rx_byte[0], rx_byte[1], rx_byte[2], rx_byte[3],
                           rx_byte[4], rx_byte[5], rx_byte[6], rx_byte[7]};
    wire [2:0]  wr_page = rx_cnt[9:7];
    wire [6:0]  wr_col  = rx_cnt[6:0];
    wire [10:0] wr_map  = {wr_buf, (3'b111 ^ wr_page), (7'h7F ^ wr_col)};

    /* 暂停不再拒绝接收: "暂停"只是主机不发新帧, FPGA 照常可接收
       (这样暂停中按快进/快退还能推一帧更新画面)。暂停只影响状态位和灯效。 */

    always @(posedge clk or negedge rst_n_i) begin
        if (!rst_n_i) begin
            rx_cnt    <= 11'd0;
            spi_shift <= 8'd0;
            bit_cnt   <= 3'd0;
            wr_buf    <= 1'b0;
            rx_run    <= 1'b0;
            overrun   <= 1'b0;
            beat_bright <= 8'd0;
            beat_phase  <= 2'd0;
            beat_valid  <= 1'b0;
        end else begin
            beat_valid <= 1'b0;

            /* CS 下降沿: 开始新事务(可能是 1 字节轮询, 也可能是整帧) */
            if (cs_fall) begin
                rx_cnt    <= 11'd0;
                spi_shift <= 8'd0;
                bit_cnt   <= 3'd0;
                rx_run    <= rx_free;
            end

            /* 字节边界统一处理: 无论是否接收都推进计数, 便于识别轮询/整帧 */
            if (sck_rise && cs_low) begin
                spi_shift <= {spi_shift[6:0], mosi_bit};
                if (bit_cnt == 3'd7) begin
                    bit_cnt <= 3'd0;

                    if (rx_run) begin
                        if (rx_cnt < FRAME_BYTES[10:0]) begin
                            frame_buf[wr_map] <= rx_flip;        // 像素: 需要 bit 反转(180°)
                        end else if (rx_cnt == FRAME_BYTES[10:0]) begin
                            beat_bright <= rx_byte;              // 亮度: 数值, 不能反转
                        end else begin
                            beat_phase  <= rx_byte[1:0];         // 相位: 数值
                            beat_valid  <= 1'b1;
                        end

                        if (rx_cnt == FRAME_BYTES[10:0] - 11'd1) begin
                            wr_buf <= ~wr_buf;                   // 视频帧写完: 交给显示端
                        end
                    end

                    rx_cnt <= rx_cnt + 11'd1;

                    if (rx_cnt == PKT_BYTES[10:0] - 11'd1) begin
                        rx_run <= 1'b0;
                        overrun <= ~rx_run;      // 整包却没被接收 -> 记一次丢包
                    end
                end else begin
                    bit_cnt <= bit_cnt + 3'd1;
                end
            end
        end
    end

    //==================== MISO: 轮询事务回状态字节 ====================
    /* 主机在每帧前发 1 字节(内容无所谓), FPGA 在这 8 个时钟里把状态移出。
       状态字节 bit 定义:
         [7] overrun  [6:5] speed  [4] rev  [3] evt_rw  [2] evt_ff
         [1] paused   [0] ready                                   */
    wire [7:0] status_byte = { beat_overrun, stat_speed, stat_rev,
                               stat_evt_rw, stat_evt_ff, stat_paused, rx_free };

    reg [7:0] miso_sr;

    always @(posedge clk or negedge rst_n_i) begin
        if (!rst_n_i) begin
            miso_sr  <= 8'd0;
            spi_miso <= 1'b0;
            evt_ack  <= 1'b0;
        end else begin
            evt_ack <= 1'b0;

            if (cs_fall) begin
                miso_sr  <= status_byte;      // MSB 先出
                spi_miso <= status_byte[7];
            end else if (sck_fall && cs_low) begin
                miso_sr  <= {miso_sr[6:0], 1'b0};
                spi_miso <= miso_sr[6];
            end

            /* 短事务(1~2 字节)结束 = 一次轮询, 清除事件锁存 */
            if (cs_rise && (rx_cnt <= 11'd2)) begin
                evt_ack <= 1'b1;
            end
        end
    end

    //==================== 丢包提示: 保持 1s ====================
    reg [25:0] err_cnt;
    always @(posedge clk or negedge rst_n_i) begin
        if (!rst_n_i)                  err_cnt <= 26'd0;
        else if (overrun)              err_cnt <= ERR_CYCLES;
        else if (err_cnt != 26'd0)     err_cnt <= err_cnt - 26'd1;
    end
    assign beat_overrun = (err_cnt != 26'd0);

    //==================== SSD1306 初始化命令表 ====================
    function [7:0] ssd1306_cmd;
        input [4:0] idx;
        begin
            case (idx)
                5'd0 : ssd1306_cmd = 8'hAE;   // display off
                5'd1 : ssd1306_cmd = 8'hD5;   // clk div
                5'd2 : ssd1306_cmd = 8'h80;
                5'd3 : ssd1306_cmd = 8'hA8;   // multiplex 63
                5'd4 : ssd1306_cmd = 8'h3F;
                5'd5 : ssd1306_cmd = 8'hD3;   // display offset 0
                5'd6 : ssd1306_cmd = 8'h00;
                5'd7 : ssd1306_cmd = 8'h40;   // start line 0
                5'd8 : ssd1306_cmd = 8'h8D;   // charge pump
                5'd9 : ssd1306_cmd = 8'h14;
                5'd10: ssd1306_cmd = 8'h20;   // page addressing
                5'd11: ssd1306_cmd = 8'h02;
                5'd12: ssd1306_cmd = 8'hC8;   // COM scan remap
                5'd13: ssd1306_cmd = 8'hA1;   // segment remap
                5'd14: ssd1306_cmd = 8'hDA;   // COM pins
                5'd15: ssd1306_cmd = 8'h12;
                5'd16: ssd1306_cmd = 8'h81;   // contrast
                5'd17: ssd1306_cmd = 8'hCF;
                5'd18: ssd1306_cmd = 8'hD9;   // precharge
                5'd19: ssd1306_cmd = 8'hF1;
                5'd20: ssd1306_cmd = 8'hDB;   // VCOMH
                5'd21: ssd1306_cmd = 8'h40;
                /* 0xAF(开显示) 不在这里发: 推迟到第一帧到达时再开,
                   否则上电会显示尚未初始化的 RAM 内容(花屏/乱码) */
                default: ssd1306_cmd = 8'h00;
            endcase
        end
    endfunction

    //==================== OLED 控制器 ====================
    reg [3:0]  state, state_back;
    reg [1:0]  init_step;
    reg [4:0]  cmd_idx;
    reg [2:0]  page_idx;
    reg [6:0]  col_idx;
    reg [7:0]  fb_rd_data;
    reg [7:0]  tx_sr;        // 待发字节(命令或像素数据)
    reg [3:0]  tx_bit;
    reg        tx_phase;
    reg [15:0] div_cnt;
    reg [23:0] num_delay, cnt_delay;
    reg        disp_on;      // 是否已发过 0xAF

    wire [10:0] mem_rd_addr = {active_buf, page_idx, col_idx};

    always @(posedge clk or negedge rst_n_i) begin
        if (!rst_n_i) begin
            state      <= S_IDLE;
            state_back <= S_IDLE;
            init_step  <= 2'd0;
            cmd_idx    <= 5'd0;
            page_idx   <= 3'd0;
            col_idx    <= 7'd0;
            fb_rd_data <= 8'd0;
            tx_sr      <= 8'd0;
            tx_bit     <= 4'd0;
            tx_phase   <= 1'b0;
            div_cnt    <= 16'd0;
            num_delay  <= 24'd0;
            cnt_delay  <= 24'd0;
            busy       <= 1'b0;
            active_buf <= 1'b0;
            rd_buf     <= 1'b0;
            disp_on    <= 1'b0;
            oled_csn   <= HIGH;
            oled_rst   <= HIGH;
            oled_dcn   <= CMD;
            oled_clk   <= HIGH;
            oled_dat   <= LOW;
        end else begin
            case (state)
                //--------------------------------------------
                S_IDLE: begin
                    init_step  <= 2'd0;
                    cmd_idx    <= 5'd0;
                    page_idx   <= 3'd0;
                    col_idx    <= 7'd0;
                    cnt_delay  <= 24'd0;
                    busy       <= 1'b0;
                    oled_csn   <= HIGH;
                    oled_rst   <= HIGH;
                    oled_dcn   <= CMD;
                    oled_clk   <= HIGH;
                    oled_dat   <= LOW;
                    state      <= S_INIT;
                end
                //--------------------------------------------
                S_INIT: begin
                    case (init_step)
                        2'd0: begin    // 复位拉低 1ms
                            oled_rst   <= LOW;
                            num_delay  <= RST_CYCLES;
                            state_back <= S_INIT;
                            state      <= S_DELAY;
                            init_step  <= 2'd1;
                        end
                        2'd1: begin    // 释放后再等 1ms
                            oled_rst   <= HIGH;
                            num_delay  <= RST_CYCLES;
                            state_back <= S_INIT;
                            state      <= S_DELAY;
                            init_step  <= 2'd2;
                        end
                        default: begin // 逐条发送初始化命令
                            if (cmd_idx >= N_CMD) begin
                                cmd_idx <= 5'd0;
                                state   <= S_WAIT;
                            end else begin
                                oled_dcn   <= CMD;
                                tx_sr      <= ssd1306_cmd(cmd_idx);
                                cmd_idx    <= cmd_idx + 5'd1;
                                state_back <= S_INIT;
                                state      <= S_TXSTART;
                            end
                        end
                    endcase
                end
                //--------------------------------------------
                S_WAIT: begin
                    busy <= 1'b0;
                    if (pending) begin
                        active_buf <= ~wr_buf;   // 刚写完的那一块
                        rd_buf     <= wr_buf;
                        page_idx   <= 3'd0;
                        col_idx    <= 7'd0;
                        busy       <= 1'b1;
                        if (!disp_on) begin
                            /* 第一帧到达才开显示, 避免上电显示未初始化 RAM */
                            oled_dcn   <= CMD;
                            tx_sr      <= 8'hAF;
                            disp_on    <= 1'b1;
                            state_back <= S_SETPAGE;
                            state      <= S_TXSTART;
                        end else begin
                            state <= S_SETPAGE;
                        end
                    end
                end
                //--------------------------------------------
                S_SETPAGE: begin
                    oled_dcn   <= CMD;
                    tx_sr      <= {5'b10110, page_idx};   // 0xB0 | page
                    state_back <= S_SETLO;
                    state      <= S_TXSTART;
                end
                S_SETLO: begin
                    oled_dcn   <= CMD;
                    tx_sr      <= 8'h00;                  // 列地址低 4bit = 0
                    state_back <= S_SETHI;
                    state      <= S_TXSTART;
                end
                S_SETHI: begin
                    oled_dcn   <= CMD;
                    tx_sr      <= 8'h10;                  // 列地址高 4bit = 0
                    state_back <= S_RD;
                    state      <= S_TXSTART;
                end
                //--------------------------------------------
                /* 读数据: S_RD 采样(地址当拍稳定), S_RD2 装载到发送移位寄存器。
                   RAM 被推断成 Simple Dual Port(地址寄存器 + 组合输出), 读延迟 1 拍 */
                S_RD: begin
                    fb_rd_data <= frame_buf[mem_rd_addr];
                    state      <= S_RD2;
                end
                S_RD2: begin
                    oled_dcn   <= DATA;
                    tx_sr      <= fb_rd_data;
                    state_back <= S_NEXTCOL;
                    state      <= S_TXSTART;
                end
                //--------------------------------------------
                S_TXSTART: begin
                    oled_csn <= LOW;
                    oled_clk <= LOW;
                    oled_dat <= tx_sr[7];
                    tx_sr    <= {tx_sr[6:0], 1'b0};
                    tx_bit   <= 4'd7;
                    tx_phase <= 1'b0;
                    div_cnt  <= HALF - 16'd1;
                    state    <= S_TX;
                end
                /* 每比特: 低电平 HALF 拍(数据保持) -> 高电平 HALF 拍(OLED 采样) */
                S_TX: begin
                    if (div_cnt != 16'd0) begin
                        div_cnt <= div_cnt - 16'd1;
                    end else begin
                        div_cnt <= HALF - 16'd1;
                        if (!tx_phase) begin
                            oled_clk <= HIGH;
                            tx_phase <= 1'b1;
                        end else begin
                            oled_clk <= LOW;
                            tx_phase <= 1'b0;
                            if (tx_bit == 4'd0) begin
                                state <= S_TXEND;
                            end else begin
                                tx_bit   <= tx_bit - 4'd1;
                                oled_dat <= tx_sr[7];
                                tx_sr    <= {tx_sr[6:0], 1'b0};
                            end
                        end
                    end
                end
                S_TXEND: begin
                    oled_csn <= HIGH;
                    state    <= state_back;
                end
                //--------------------------------------------
                S_NEXTCOL: begin
                    if (col_idx == COLS - 1) begin
                        col_idx <= 7'd0;
                        if (page_idx == PAGES - 1) begin
                            busy  <= 1'b0;
                            state <= S_WAIT;
                        end else begin
                            page_idx <= page_idx + 3'd1;
                            state    <= S_SETPAGE;
                        end
                    end else begin
                        col_idx <= col_idx + 7'd1;
                        state   <= S_RD;
                    end
                end
                //--------------------------------------------
                S_DELAY: begin
                    if (cnt_delay >= num_delay) begin
                        cnt_delay <= 24'd0;
                        state     <= state_back;
                    end else begin
                        cnt_delay <= cnt_delay + 24'd1;
                    end
                end
                default: state <= S_IDLE;
            endcase
        end
    end

    //==================== 握手 ====================
    /* frame_done 仍保留(作为状态字节 bit0 的硬件版本, 也可给示波器看):
       1 = 有空闲缓冲。暂停不再影响它 —— 暂停期间主机只是不发帧,
       但按快进/快退时仍要能推一帧更新画面。 */
    always @(posedge clk or negedge rst_n_i) begin
        if (!rst_n_i) frame_done <= 1'b0;
        else          frame_done <= rx_free;
    end

endmodule

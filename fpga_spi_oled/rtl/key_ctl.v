//==============================================================================
// 三键控制: 快退(M15) / 暂停(N15) / 快进(E16)
//
//   短按 (< SHORT_MAX_MS)   -> 产生 evt_rw / evt_ff 事件(锁存, 由 evt_ack 清除)
//   长按 (>= SHORT_MAX_MS)  -> 进入倍速: 500ms -> 2x, 1500ms -> 4x
//                              快进键长按 = 正放, 快退键长按 = 倒放(rev=1)
//   松开                    -> 回到 1x、rev=0
//   暂停键                  -> 按一下翻转 paused
//
// 输出给 spi_frame_oled 拼状态字节:
//   paused / speed[1:0](0=1x,1=2x,2=4x) / rev / evt_ff / evt_rw
//==============================================================================
`timescale 1ns / 1ps

module key_ctl #(
    parameter integer CLK_HZ       = 50000000,
    parameter integer DEBOUNCE_MS  = 20,      // 按键消抖(仿真时可调小)
    parameter integer SHORT_MAX_MS = 500,     // 小于此值算短按
    parameter integer SPEED_2X_MS  = 500,     // 按住超过此值 -> 2x
    parameter integer SPEED_4X_MS  = 1500     // 按住超过此值 -> 4x
)(
    input  wire clk,
    input  wire rst_n,

    input  wire key_rw_n,       // 快退 M15
    input  wire key_pause_n,    // 暂停 N15
    input  wire key_ff_n,       // 快进 E16

    input  wire evt_ack,        // 主机已读取事件, 清除锁存

    output reg        paused,
    output reg  [1:0] speed,    // 0=1x 1=2x 2=4x
    output reg        rev,      // 1 = 倒放
    output reg        evt_ff,   // 短按快进(锁存)
    output reg        evt_rw    // 短按快退(锁存)
);

    localparam integer T2X_I  = (CLK_HZ / 1000) * SPEED_2X_MS;
    localparam integer T4X_I  = (CLK_HZ / 1000) * SPEED_4X_MS;
    localparam [26:0] T2X = T2X_I[26:0];
    localparam [26:0] T4X = T4X_I[26:0];

    //---------------- 三个按键消抖 ----------------
    wire ff_pressed, ff_press, ff_release;
    wire rw_pressed, rw_press, rw_release;
    wire ps_pressed, ps_press, ps_release;

    key_debounce #(
        .CLK_HZ      (CLK_HZ),
        .DEBOUNCE_MS (DEBOUNCE_MS)
    ) u_ff (
        .clk(clk), .rst_n(rst_n), .key_n(key_ff_n),
        .pressed(ff_pressed), .press_pulse(ff_press), .release_pulse(ff_release)
    );
    key_debounce #(
        .CLK_HZ      (CLK_HZ),
        .DEBOUNCE_MS (DEBOUNCE_MS)
    ) u_rw (
        .clk(clk), .rst_n(rst_n), .key_n(key_rw_n),
        .pressed(rw_pressed), .press_pulse(rw_press), .release_pulse(rw_release)
    );
    key_debounce #(
        .CLK_HZ      (CLK_HZ),
        .DEBOUNCE_MS (DEBOUNCE_MS)
    ) u_ps (
        .clk(clk), .rst_n(rst_n), .key_n(key_pause_n),
        .pressed(ps_pressed), .press_pulse(ps_press), .release_pulse(ps_release)
    );

    //---------------- 暂停键: 按一下翻转 ----------------
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) paused <= 1'b0;
        else if (ps_press) paused <= ~paused;
    end

    //---------------- 按住时长计数 ----------------
    reg [26:0] ff_cnt, rw_cnt;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            ff_cnt <= 27'd0;
        end else if (!ff_pressed) begin
            ff_cnt <= 27'd0;
        end else if (ff_cnt < T4X) begin
            ff_cnt <= ff_cnt + 27'd1;
        end
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            rw_cnt <= 27'd0;
        end else if (!rw_pressed) begin
            rw_cnt <= 27'd0;
        end else if (rw_cnt < T4X) begin
            rw_cnt <= rw_cnt + 27'd1;
        end
    end

    //---------------- 长按标志（关键：不能用松开时的 cnt 判断）
    /* pressed 落下时 ff_cnt 会在同一拍被清零，而 release_pulse 晚一拍才到，
       直接比较 ff_cnt 会把长按误判成短按。这里用"曾经到达过门限"的锁存标志。 */
    reg ff_was_long, rw_was_long;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            ff_was_long <= 1'b0;
        end else if (ff_press) begin
            ff_was_long <= 1'b0;
        end else if (ff_pressed && (ff_cnt >= T2X)) begin
            ff_was_long <= 1'b1;
        end
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            rw_was_long <= 1'b0;
        end else if (rw_press) begin
            rw_was_long <= 1'b0;
        end else if (rw_pressed && (rw_cnt >= T2X)) begin
            rw_was_long <= 1'b1;
        end
    end

    //---------------- 短按 -> 事件 ----------------
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            evt_ff <= 1'b0;
            evt_rw <= 1'b0;
        end else begin
            if (evt_ack) begin
                evt_ff <= 1'b0;
                evt_rw <= 1'b0;
            end else begin
                /* 松开时若从未到达长按门限 -> 判定为短按 */
                if (ff_release && !ff_was_long) evt_ff <= 1'b1;
                if (rw_release && !rw_was_long) evt_rw <= 1'b1;
            end
        end
    end

    //---------------- 长按 -> 倍速 / 方向 ----------------
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            speed <= 2'd0;
            rev   <= 1'b0;
        end else begin
            if (rw_cnt >= T4X)      speed <= 2'd2;          // 4x
            else if (rw_cnt >= T2X) speed <= 2'd1;          // 2x
            else if (ff_cnt >= T4X) speed <= 2'd2;          // 4x
            else if (ff_cnt >= T2X) speed <= 2'd1;          // 2x
            else                    speed <= 2'd0;          // 1x
            rev <= (rw_cnt >= T2X);                          // 快退长按 = 倒放
        end
    end

endmodule

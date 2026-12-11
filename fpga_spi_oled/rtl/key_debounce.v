//==============================================================================
// 按键消抖: 2 级同步 -> 电平稳定 DEBOUNCE_MS -> 输出
//   pressed     消抖后的"按下"电平 (1 = 按着, 板上有 10K 上拉, 按下为 0)
//   press_pulse 按下的那一拍脉冲
//   release_pulse 松开的那一拍脉冲
//==============================================================================
`timescale 1ns / 1ps

module key_debounce #(
    parameter integer CLK_HZ      = 50000000,
    parameter integer DEBOUNCE_MS = 20
)(
    input  wire clk,
    input  wire rst_n,
    input  wire key_n,          // 低有效
    output wire pressed,        // 1 = 按着
    output reg  press_pulse,    // 按下瞬间 1 拍
    output reg  release_pulse   // 松开瞬间 1 拍
);

    localparam integer CNT_I = (CLK_HZ / 1000) * DEBOUNCE_MS;
    localparam [19:0]  CNT_MAX = CNT_I[19:0];

    //---- 2 级同步 ----
    reg [1:0] key_sync;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) key_sync <= 2'b11;
        else        key_sync <= {key_sync[0], key_n};
    end
    wire key_raw = key_sync[1];

    //---- 电平稳定 DEBOUNCE_MS ----
    reg [19:0] cnt;
    reg        stable;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            cnt    <= 20'd0;
            stable <= 1'b1;
        end else if (key_raw != stable) begin
            if (cnt == CNT_MAX - 20'd1) begin
                cnt    <= 20'd0;
                stable <= key_raw;
            end else begin
                cnt <= cnt + 20'd1;
            end
        end else begin
            cnt <= 20'd0;
        end
    end

    assign pressed = ~stable;

    //---- 边沿脉冲 ----
    reg stable_d;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) stable_d <= 1'b1;
        else        stable_d <= stable;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            press_pulse   <= 1'b0;
            release_pulse <= 1'b0;
        end else begin
            press_pulse   <= (stable_d & ~stable);   // 1->0 按下
            release_pulse <= (~stable_d & stable);   // 0->1 松开
        end
    end

endmodule

//==============================================================================
// 节拍灯效: 4 路 PWM + 帧间插值 + 暂停慢闪 + 丢包闪烁
//
// 输入(每包视频帧附带 2 字节):
//   beat_bright 0..255  亮度 -> PWM 占空比
//   beat_phase  0..3    当前点亮的 LED 编号
//   beat_valid  1 拍脉冲, 表示上面两个值已更新
//
// 行为:
//   正常  : 只有 led[cur_phase] 以 level 亮度点亮, 其余熄灭
//            同一相位下 level 在一帧(33ms)内线性过渡到新亮度 -> 呼吸平滑
//            相位切换时直接跳到新亮度(表里强拍本来就是峰值, 直接闪)
//   暂停  : 只有 led[3] 以 PAUSE_BRIGHT 慢闪, 其它熄灭
//   丢包  : 4 路同时按 ERR_BLINK 快闪 (优先级最高, 保持 1s)
//
// PWM: 8 位, 50MHz 下 = 195kHz, 无可见闪烁
//==============================================================================
`timescale 1ns / 1ps

module beat_led #(
    parameter integer CLK_HZ        = 50000000,
    parameter integer RAMP_MS       = 33,     // 帧间插值时长(约一帧)
    parameter integer PAUSE_BLINK_MS= 500,    // 暂停慢闪半周期 -> 1Hz
    parameter [7:0]   PAUSE_BRIGHT  = 8'd64,  // 暂停指示灯亮度
    parameter integer ERR_BLINK_MS  = 250,    // 丢包快闪半周期 -> 2Hz
    parameter integer LED_MODE      = 1       // 见下
)(
    input  wire clk,
    input  wire rst_n,

    input  wire [7:0] beat_bright,
    input  wire [1:0] beat_phase,
    input  wire       beat_valid,

    input  wire paused,
    input  wire overrun,
    output wire [3:0] led
);

    /* LED_MODE:
     *   0 = 单灯流水: 只点亮 beat_phase 指定的那一路 (跟节拍表里的相位)
     *   1 = 四灯全亮: 四路同亮度, 一起呼吸 (相位不用)
     *   2 = VU 柱状 : 亮度每 64 递增一档, 依次点亮 1->2->3->4 颗
     */
    localparam integer MODE = LED_MODE;

    localparam integer RAMP_I  = (CLK_HZ / 1000) * RAMP_MS;
    localparam integer PAUSE_I = (CLK_HZ / 1000) * PAUSE_BLINK_MS;
    localparam integer ERR_I   = (CLK_HZ / 1000) * ERR_BLINK_MS;

    localparam [20:0] RAMP_MAX  = RAMP_I[20:0];
    localparam [25:0] PAUSE_MAX = PAUSE_I[25:0];
    localparam [23:0] ERR_MAX   = ERR_I[23:0];

    //==================== PWM 载波 ====================
    reg [7:0] pwm_cnt;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) pwm_cnt <= 8'd0;
        else        pwm_cnt <= pwm_cnt + 8'd1;
    end

    //==================== 帧间插值 ====================
    reg [7:0]  level;       // 当前亮度(渐变量)
    reg [7:0]  target;      // 本帧目标亮度
    reg [1:0]  cur_phase;   // 当前点亮的灯
    reg [20:0] ramp_cnt;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            level     <= 8'd0;
            target    <= 8'd0;
            cur_phase <= 2'd0;
            ramp_cnt  <= 21'd0;
        end else if (beat_valid) begin
            target <= beat_bright;
            if (beat_phase != cur_phase) begin
                /* 相位切换: 不做插值, 直接跳到本帧亮度(强拍瞬亮) */
                cur_phase <= beat_phase;
                level     <= beat_bright;
                ramp_cnt  <= 21'd0;
            end
        end else begin
            if (ramp_cnt >= RAMP_MAX) begin
                ramp_cnt <= 21'd0;
                if (level < target)      level <= level + 8'd1;
                else if (level > target) level <= level - 8'd1;
            end else begin
                ramp_cnt <= ramp_cnt + 21'd1;
            end
        end
    end

    //==================== 闪烁计时 ====================
    reg [25:0] pause_cnt;
    reg        pause_on;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            pause_cnt <= 26'd0;
            pause_on  <= 1'b0;
        end else if (pause_cnt >= PAUSE_MAX) begin
            pause_cnt <= 26'd0;
            pause_on  <= ~pause_on;
        end else begin
            pause_cnt <= pause_cnt + 26'd1;
        end
    end

    reg [23:0] err_cnt;
    reg        err_on;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            err_cnt <= 24'd0;
            err_on  <= 1'b0;
        end else if (err_cnt >= ERR_MAX) begin
            err_cnt <= 24'd0;
            err_on  <= ~err_on;
        end else begin
            err_cnt <= err_cnt + 24'd1;
        end
    end

    //==================== 4 路占空比 ====================
    reg [7:0] duty0, duty1, duty2, duty3;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            duty0 <= 8'd0; duty1 <= 8'd0; duty2 <= 8'd0; duty3 <= 8'd0;
        end else if (overrun) begin
            /* 丢包提示优先: 4 路齐闪 */
            duty0 <= err_on ? 8'hFF : 8'd0;
            duty1 <= err_on ? 8'hFF : 8'd0;
            duty2 <= err_on ? 8'hFF : 8'd0;
            duty3 <= err_on ? 8'hFF : 8'd0;
        end else if (paused) begin
            /* 暂停: 只留 LED3 慢闪 */
            duty0 <= 8'd0;
            duty1 <= 8'd0;
            duty2 <= 8'd0;
            duty3 <= pause_on ? PAUSE_BRIGHT : 8'd0;
        end else begin
            duty0 <= 8'd0;
            duty1 <= 8'd0;
            duty2 <= 8'd0;
            duty3 <= 8'd0;
            if (MODE == 0) begin
                /* 单灯流水: 只点亮相位指定的那一路 */
                case (cur_phase)
                    2'd0: duty0 <= level;
                    2'd1: duty1 <= level;
                    2'd2: duty2 <= level;
                    2'd3: duty3 <= level;
                endcase
            end else if (MODE == 1) begin
                /* 四灯全亮: 四路同亮度一起呼吸 */
                duty0 <= level;
                duty1 <= level;
                duty2 <= level;
                duty3 <= level;
            end else begin
                /* VU 柱: 亮度每 64 递增一档, 依次点亮 1->2->3->4 颗 */
                case (level[7:6])
                    2'd0: begin duty0 <= level; end
                    2'd1: begin duty0 <= level; duty1 <= level; end
                    2'd2: begin duty0 <= level; duty1 <= level; duty2 <= level; end
                    default: begin duty0 <= level; duty1 <= level;
                                   duty2 <= level; duty3 <= level; end
                endcase
            end
        end
    end

    //==================== PWM 输出 (LED 高电平点亮) ====================
    assign led[0] = (pwm_cnt < duty0);
    assign led[1] = (pwm_cnt < duty1);
    assign led[2] = (pwm_cnt < duty2);
    assign led[3] = (pwm_cnt < duty3);

endmodule

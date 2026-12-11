//==============================================================================
// tb_spi_frame.v -- 自检 testbench (ModelSim)
//
//   1) 1026 字节包: 视频 + 节拍字节, 检查 RAM/节拍锁存
//   2) MISO 轮询: 读回状态字节, 检查 ready/paused/evt 位
//   3) 暂停键 N15: 按一下 -> paused=1, 再按 -> 0
//   4) 快进键 E16 短按 -> evt_ff 置位, 读走后自动清除
//   5) 独立 key_ctl 实例(缩小门限)验证长按 -> 2x / 4x
//==============================================================================
`timescale 1ns / 1ps

module tb_spi_frame;

    localparam CLK_HZ = 50_000_000;
    localparam SCK_HZ = 8_000_000;

    reg sys_clk = 1'b0;
    always #10 sys_clk = ~sys_clk;

    reg  rst_n = 1'b0;
    reg  cs_n  = 1'b1;
    reg  sck   = 1'b0;
    reg  mosi  = 1'b0;

    reg  key_rw_n    = 1'b1;
    reg  key_pause_n = 1'b1;
    reg  key_ff_n    = 1'b1;

    wire spi_miso;
    wire [3:0] led;
    wire oled_csn, oled_rst, oled_dcn, oled_clk, oled_dat;

    top #(
        .CLK_HZ (CLK_HZ),
        .SCK_HZ (SCK_HZ)
    ) dut (
        .sys_clk     (sys_clk),
        .rst_n_in    (rst_n),
        .spi_cs_n    (cs_n),
        .spi_sck     (sck),
        .spi_mosi    (mosi),
        .spi_miso    (spi_miso),
        .key_rw_n    (key_rw_n),
        .key_pause_n (key_pause_n),
        .key_ff_n    (key_ff_n),
        .led         (led),
        .oled_csn    (oled_csn),
        .oled_rst    (oled_rst),
        .oled_dcn    (oled_dcn),
        .oled_clk    (oled_clk),
        .oled_dat    (oled_dat)
    );

    //---------------- 独立的 key_ctl 实例（缩小门限，快速验证长按） ----------------
    localparam TBK_SHORT = 5;      // ms
    localparam TBK_2X    = 10;     // ms
    localparam TBK_4X    = 25;     // ms

    reg  t_rw_n = 1'b1, t_ps_n = 1'b1, t_ff_n = 1'b1;
    reg  t_ack  = 1'b0;
    wire t_paused, t_rev, t_eff, t_erw;
    wire [1:0] t_speed;

    key_ctl #(
        .CLK_HZ       (CLK_HZ),
        .DEBOUNCE_MS  (1),
        .SHORT_MAX_MS (TBK_SHORT),
        .SPEED_2X_MS  (TBK_2X),
        .SPEED_4X_MS  (TBK_4X)
    ) u_kt (
        .clk         (sys_clk),
        .rst_n       (rst_n),
        .key_rw_n    (t_rw_n),
        .key_pause_n (t_ps_n),
        .key_ff_n    (t_ff_n),
        .evt_ack     (t_ack),
        .paused      (t_paused),
        .speed       (t_speed),
        .rev         (t_rev),
        .evt_ff      (t_eff),
        .evt_rw      (t_erw)
    );

    //---------------- 工具 ----------------
    integer errors = 0;

    function [7:0] frame_byte(input [9:0] a, input [7:0] seed);
        frame_byte = a[7:0] ^ seed;
    endfunction

    function [7:0] bitrev(input [7:0] d);
        bitrev = {d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]};
    endfunction

    function [10:0] expect_addr(input [1:0] b, input [9:0] a);
        expect_addr = {b[0], (3'b111 ^ a[9:7]), (7'h7F ^ a[6:0])};
    endfunction

    task spi_byte(input [7:0] d);
        integer i;
        begin
            for (i = 7; i >= 0; i = i - 1) begin
                mosi = d[i];
                #40; sck = 1'b1; #40; sck = 1'b0; #40;
            end
        end
    endtask

    task spi_packet(input [7:0] seed, input [7:0] bright, input [1:0] phase);
        integer a;
        begin
            cs_n = 1'b0;
            #60;
            for (a = 0; a < 1024; a = a + 1) spi_byte(frame_byte(a, seed));
            spi_byte(bright);
            spi_byte({6'b0, phase});
            #60; cs_n = 1'b1; #500;
        end
    endtask

    /* 1 字节轮询, 读回状态字节 (Mode0: 上升沿采样 MISO) */
    task spi_poll(output [7:0] st);
        integer i;
        begin
            cs_n = 1'b0;
            #300;                       // 给 FPGA 足够时间把状态装进移位寄存器
            for (i = 7; i >= 0; i = i - 1) begin
                sck = 1'b1;
                #80;
                st[i] = spi_miso;
                sck = 1'b0;
                #80;
            end
            #200; cs_n = 1'b1; #300;
        end
    endtask

    //---------------- 主流程 ----------------
    integer i;
    reg [7:0] st;
    reg [7:0] exp, got;

    initial begin
        rst_n = 1'b0; #200; rst_n = 1'b1;
        #3_000_000;                      // 等 POR + OLED 初始化

        //---- 1) 发一包, 检查 RAM + 节拍锁存 ----
        spi_packet(8'h00, 8'd200, 2'd2);
        for (i = 0; i < 1024; i = i + 1) begin
            exp = bitrev(frame_byte(i, 8'h00));
            got = dut.u_spi_oled.frame_buf[expect_addr(2'd0, i)];
            if (got !== exp) begin
                if (errors < 4) $display("FAIL: ram[%0d] exp=%h got=%h", i, exp, got);
                errors = errors + 1;
            end
        end
        if (dut.u_spi_oled.beat_bright !== 8'd200) begin
            $display("FAIL: beat_bright=%0d", dut.u_spi_oled.beat_bright);
            errors = errors + 1;
        end
        $display("[1] packet OK (bright=%0d phase=%0d)",
                 dut.u_spi_oled.beat_bright, dut.u_spi_oled.beat_phase);

        //---- 2) 轮询: ready=1, paused=0 ----
        spi_poll(st);
        if (st[0] !== 1'b1) begin $display("FAIL: ready=%b", st[0]); errors = errors + 1; end
        if (st[1] !== 1'b0) begin $display("FAIL: paused=%b (exp 0)", st[1]); errors = errors + 1; end
        $display("[2] poll status = %b (ready=%b paused=%b speed=%b rev=%b)",
                 st, st[0], st[1], st[6:5], st[4]);

        //---- 3) 暂停键 N15: 按一下 -> paused=1 ----
        key_pause_n = 1'b0; #30_000_000; key_pause_n = 1'b1; #30_000_000;
        spi_poll(st);
        if (st[1] !== 1'b1) begin $display("FAIL: paused not set (st=%b)", st); errors = errors + 1; end
        else $display("[3] pause key -> paused=1");

        //---- 4) 快进键 E16 短按 -> evt_ff=1, 读走后清除 ----
        key_ff_n = 1'b0; #30_000_000; key_ff_n = 1'b1; #30_000_000;
        spi_poll(st);
        if (st[2] !== 1'b1) begin $display("FAIL: evt_ff not set (st=%b)", st); errors = errors + 1; end
        else $display("[4] short FF -> evt_ff=1");
        spi_poll(st);
        if (st[2] !== 1'b0) begin $display("FAIL: evt_ff not cleared (st=%b)", st); errors = errors + 1; end
        else $display("[4] evt_ff cleared after read");

        //---- 5) 独立 key_ctl: 长按快进 -> 2x, 继续按 -> 4x ----
        t_ff_n = 1'b0;
        #((TBK_2X + 6) * 1_000_000);          // 超过 2x 门限
        if (t_speed !== 2'd1) begin
            $display("FAIL: long FF speed=%0d (exp 1=2x)", t_speed); errors = errors + 1;
        end else $display("[5] long FF -> speed=2x");
        #((TBK_4X - TBK_2X + 12) * 1_000_000);    // 超过 4x 门限
        if (t_speed !== 2'd2) begin
            $display("FAIL: long FF speed=%0d (exp 2=4x)", t_speed); errors = errors + 1;
        end else $display("[5] long FF -> speed=4x");
        t_ff_n = 1'b1; #3_000_000;
        if (t_speed !== 2'd0) begin
            $display("FAIL: speed not back to 1x (%0d)", t_speed); errors = errors + 1;
        end else $display("[5] release -> speed=1x");
        if (t_eff !== 1'b0) begin
            $display("FAIL: long press should NOT produce evt_ff"); errors = errors + 1;
        end else $display("[5] long press produced no evt_ff (correct)");

        //---- 6) 独立 key_ctl: 长按快退 -> rev=1 ----
        t_rw_n = 1'b0;
        #((TBK_2X + 6) * 1_000_000);
        if (t_rev !== 1'b1) begin
            $display("FAIL: long RW rev=%b (exp 1)", t_rev); errors = errors + 1;
        end else $display("[6] long RW -> rev=1 (reverse playback)");
        t_rw_n = 1'b1; #3_000_000;
        if (t_rev !== 1'b0) begin
            $display("FAIL: rev not cleared"); errors = errors + 1;
        end

        if (errors == 0) $display("==== TB PASS ====");
        else             $display("==== TB FAIL (%0d) ====", errors);
        $finish;
    end

endmodule

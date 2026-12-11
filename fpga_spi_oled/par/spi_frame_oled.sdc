#====================================================================
# spi_frame_oled.sdc
#   sys_clk = 50MHz (PIN_E1); 其余引脚都是慢速/异步信号
#====================================================================

#---- 系统时钟 ----
create_clock -name sys_clk -period 20.000 [get_ports sys_clk]

#---- SPI slave 输入: 已用 3 级同步器 + 边沿检测, 按异步处理 ----
set_false_path -from [get_ports {spi_cs_n spi_sck spi_mosi}]

#---- 按键: 20ms 消抖, 异步 ----
set_false_path -from [get_ports {key_rw_n key_pause_n key_ff_n}]

#---- 状态输出/灯效: 由 H750 轮询或由人眼看, 无固定采样时钟 ----
set_false_path -to [get_ports {spi_miso}]
set_false_path -to [get_ports {led[*]}]

derive_clock_uncertainty

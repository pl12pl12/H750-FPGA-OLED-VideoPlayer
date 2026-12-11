/**
  ******************************************************************************
  * @file    fpga_link.h
  * @brief   H750 -> FPGA 的帧传输 + 状态轮询（MISO 复用）。
  *
  *          接线（和之前一样，只是线上的信号语义变了）：
  *            PB13 = SPI2_SCK, PB15 = SPI2_MOSI  -> FPGA R11/R12
  *            PB12 = 软件片选                      -> FPGA R10
  *            PB14 = SPI2_MISO                     -> FPGA R9
  *
  *          每帧前发 1 字节"轮询事务"，FPGA 在 MISO 上回一个状态字节：
  *            bit0 ready   bit1 paused  bit2 evt_ff  bit3 evt_rw
  *            bit4 rev     bit5..6 speed(0=1x,1=2x,2=4x)  bit7 overrun
  ******************************************************************************
  */
#ifndef FPGA_LINK_H
#define FPGA_LINK_H

#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FPGA_ST_READY       (1u << 0)
#define FPGA_ST_PAUSED      (1u << 1)
#define FPGA_ST_EVT_FF      (1u << 2)
#define FPGA_ST_EVT_RW      (1u << 3)
#define FPGA_ST_REV         (1u << 4)
#define FPGA_ST_SPEED_MASK  (3u << 5)
#define FPGA_ST_OVERRUN     (1u << 7)

/** 初始化：片选置高（PB14 保持 SPI2_MISO 复用，不再改成 GPIO） */
void fpga_link_init(void);

/** 轮询一次，返回状态字节；同时清掉 FPGA 里的事件锁存 */
uint8_t fpga_link_poll(void);

/** 用 SPI2 阻塞发送一帧（CS 由本函数控制） */
app_status_t fpga_link_send_frame_blocking(const uint8_t *data, uint32_t len, uint32_t timeout_ms);

/** 用 SPI2 TX DMA 发送一帧（CS 在传输完成回调里释放） */
app_status_t fpga_link_send_frame_dma(const uint8_t *data, uint32_t len, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* FPGA_LINK_H */

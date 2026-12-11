/**
  ******************************************************************************
  * @file    nor_flash.h
  * @brief   QSPI NOR Flash（BY25Q128 / W25Q128 类）底层驱动。
  *
  *          只保留实际用到的命令，参数沿用原工程实测值：
  *            0x05 读状态   0x06 写使能    0x20 扇区擦除(4KB)
  *            0x02 页编程   0x03 普通读(1-1-1)
  ******************************************************************************
  */
#ifndef NOR_FLASH_H
#define NOR_FLASH_H

#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NOR_FLASH_SECTOR_SIZE    4096u
#define NOR_FLASH_PAGE_SIZE      256u

/** 轮询 SR1 的 BUSY 位，直到 Flash 空闲 */
app_status_t nor_flash_wait_ready(uint32_t timeout_ms);

/** 写使能（0x06） */
app_status_t nor_flash_write_enable(void);

/** 4KB 扇区擦除（0x20），内部等待就绪 */
app_status_t nor_flash_erase_sector(uint32_t addr);

/** 擦除 [addr, addr+len) 覆盖到的所有扇区 */
app_status_t nor_flash_erase_range(uint32_t addr, uint32_t len);

/** 页编程（0x02）。len <= 256 且不得跨 256 字节页边界 */
app_status_t nor_flash_program_page(uint32_t addr, const uint8_t *data, uint32_t len);

/** 普通读（0x03，1-1-1） */
app_status_t nor_flash_read(uint32_t addr, uint8_t *buf, uint32_t len);

/** Quad 输出快速读（0x6B，1-1-4）。dummy_cycles 由 Flash 型号决定（BY25Q128 用 8） */
app_status_t nor_flash_read_quad(uint32_t addr, uint8_t *buf, uint32_t len, uint8_t dummy_cycles);

#ifdef __cplusplus
}
#endif

#endif /* NOR_FLASH_H */

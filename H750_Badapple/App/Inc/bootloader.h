/**
  ******************************************************************************
  * @file    bootloader.h
  * @brief   串口烧录模式：YMODEM 接收 badapple.bin 写入 QSPI Flash。
  *
  *          对应 Keil target "Bootloader"（Define: APP_TARGET_BOOTLOADER）。
  ******************************************************************************
  */
#ifndef BOOTLOADER_H
#define BOOTLOADER_H

#ifdef __cplusplus
extern "C" {
#endif

/** 阻塞执行：擦除 -> 等待 YMODEM -> 写 Flash -> 回读校验。成功后可复位 */
void bootloader_run(void);

#ifdef __cplusplus
}
#endif

#endif /* BOOTLOADER_H */

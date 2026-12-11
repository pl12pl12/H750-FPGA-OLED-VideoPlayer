/**
  ******************************************************************************
  * @file    log.h
  * @brief   基于 USART1 的调试输出。
  *
  *          全部为阻塞式发送：与 SPI/DMA 中断不冲突，也不需要重定向 printf。
  *          Bootloader 的 YMODEM 也在同一个串口上跑，日志量请控制在少量几行。
  ******************************************************************************
  */
#ifndef LOG_H
#define LOG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 格式化输出（不自动换行），fmt 长度限制 128 字节 */
void log_printf(const char *fmt, ...);

/** 输出一行并以 "\r\n" 结尾 */
void log_line(const char *fmt, ...);

/** 打印十六进制数组，形如 "tag[0..15]: 00 01 ..." */
void log_hex(const char *tag, const uint8_t *data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* LOG_H */

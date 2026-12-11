/**
  ******************************************************************************
  * @file    crc32.h
  * @brief   CRC32 (poly 0xEDB88320, 反射, init 0xFFFFFFFF, 结果再取反)。
  *          用于 Flash 完整性校验: 烧录时算一遍, 播放器启动时再算一遍比对。
  ******************************************************************************
  */
#ifndef CRC32_H
#define CRC32_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t crc32_begin(void);
uint32_t crc32_feed(uint32_t crc, const void *data, uint32_t len);
uint32_t crc32_end(uint32_t crc);

#ifdef __cplusplus
}
#endif

#endif /* CRC32_H */

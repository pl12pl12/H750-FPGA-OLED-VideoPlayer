/**
  ******************************************************************************
  * @file    flash_meta.h
  * @brief   QSPI Flash 元数据头（放在 FLASH_META_ADDR，由 Bootloader 写入）。
  *
  *          Player 启动时读它做三重校验：
  *            1) magic / version / 数量字段
  *            2) 视频区 CRC32
  *            3) 节拍表 CRC32
  ******************************************************************************
  */
#ifndef FLASH_META_H
#define FLASH_META_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint32_t magic;            /**< FLASH_META_MAGIC */
    uint32_t version;          /**< FLASH_META_VERSION */
    uint32_t frame_count;      /**< BEAT_COUNT / FRAME_COUNT */
    uint32_t frame_bytes;      /**< FRAME_BYTES */
    uint32_t beat_count;       /**< BEAT_COUNT */
    uint32_t beat_entry_bytes; /**< BEAT_ENTRY_BYTES */
    uint32_t video_crc;        /**< 视频区 CRC32 */
    uint32_t beat_crc;         /**< 节拍表 CRC32 */
} flash_meta_t;

#ifdef __cplusplus
}
#endif

#endif /* FLASH_META_H */

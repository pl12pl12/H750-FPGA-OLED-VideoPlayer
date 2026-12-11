/**
  ******************************************************************************
  * @file    fs_port.h
  * @brief   littlefs 到 QSPI NOR Flash 的移植层。
  *
  *          整片 16 MB 交给 littlefs（block 4 KB / prog 256 B，正好是 NOR 的
  *          擦除与页编程粒度，不需要像 FatFS 那样伪装 512 B 逻辑扇区）。
  *
  *          静态内存（不用 malloc）：
  *            read cache 512 + prog cache 512 + lookahead 512 + file buffer 512
  *          ≈ 2 KB。
  ******************************************************************************
  */
#ifndef FS_PORT_H
#define FS_PORT_H

#include "app_config.h"
#include "lfs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FS_BLOCK_SIZE       4096u
#define FS_BLOCK_COUNT      4096u          /* 4096 x 4KB = 16 MB (BY25Q128) */
#define FS_READ_SIZE        256u
#define FS_PROG_SIZE        256u
#define FS_CACHE_SIZE       512u
#define FS_LOOKAHEAD_SIZE   512u
#define FS_BLOCK_CYCLES     500u           /* 磨损均衡: 元数据换块周期 */

/* 文件路径 */
#define FS_PATH_VIDEO       "/video.rle"
#define FS_PATH_BEAT        "/beat.bin"
#define FS_PATH_MANIFEST    "/manifest.bin"

/* 清单：烧录时由 Bootloader 写入，播放器启动时校验 */
#define FS_MANIFEST_MAGIC   0x4C504142ul   /* 'B','A','P','L' */
#define FS_MANIFEST_VERSION 2u

typedef struct
{
    uint32_t magic;
    uint32_t version;
    uint32_t frame_count;      /* 视频帧数 */
    uint32_t video_size;       /* /video.rle 字节数 */
    uint32_t video_crc;        /* /video.rle 的 CRC32 */
    uint32_t beat_size;        /* /beat.bin 字节数 */
    uint32_t beat_crc;         /* /beat.bin 的 CRC32 */
    uint32_t beat_entry_bytes; /* 2 */
} fs_manifest_t;

/**
  * @brief  挂载文件系统
  * @param  allow_format  true  = 挂载失败就格式化（只给 Bootloader 用）
  *                       false = 挂载失败直接返回错误（Player 绝不允许抹数据）
  */
app_status_t fs_mount(bool allow_format);

/** 卸载 */
void fs_unmount(void);

/** littlefs 句柄（packbits.c 等需要） */
extern lfs_t        g_lfs;
extern bool         g_fs_mounted;
extern uint8_t      g_fs_file_buf[FS_CACHE_SIZE];

#ifdef __cplusplus
}
#endif

#endif /* FS_PORT_H */

/**
  ******************************************************************************
  * @file    fs_port.c
  * @brief   littlefs 移植层：块设备回调 + 静态缓冲 + 挂载。
  ******************************************************************************
  */
#include "fs_port.h"

#include <string.h>

#include "lfs.h"
#include "nor_flash.h"
#include "quadspi.h"
#include "log.h"

/* ---------------- 静态缓冲（LFS_NO_MALLOC） ---------------- */
static uint8_t s_read_buf[FS_CACHE_SIZE];
static uint8_t s_prog_buf[FS_CACHE_SIZE];
static uint8_t s_lookahead[FS_LOOKAHEAD_SIZE];

/* 只在挂载前的"超级块检查"里用，一次性读完一个块 */
static uint8_t s_scan_buf[FS_BLOCK_SIZE];

lfs_t        g_lfs;
bool         g_fs_mounted = false;

/* 文件缓冲：同一时刻只打开一个文件时共用这一块。
   Player 播放期间只开 video.rle，Bootloader 一次只写一个文件，够用。 */
uint8_t      g_fs_file_buf[FS_CACHE_SIZE];

/* ---------------- 块设备回调 ---------------- */
static int fs_read_cb(const struct lfs_config *c, lfs_block_t block,
                      lfs_off_t off, void *buffer, lfs_size_t size)
{
    uint32_t addr = (uint32_t)block * c->block_size + (uint32_t)off;

    if (nor_flash_read(addr, (uint8_t *)buffer, size) != APP_OK)
    {
        return LFS_ERR_IO;
    }
    return 0;
}

static int fs_prog_cb(const struct lfs_config *c, lfs_block_t block,
                      lfs_off_t off, const void *buffer, lfs_size_t size)
{
    uint32_t addr = (uint32_t)block * c->block_size + (uint32_t)off;
    const uint8_t *p = (const uint8_t *)buffer;
    uint32_t left = size;

    /* littlefs 给的 off/size 都是 prog_size(256) 的整数倍，
       正好一个 NOR 页，不会跨页。仍按 256 逐块写，保守一点。 */
    while (left > 0u)
    {
        uint32_t n = (left > NOR_FLASH_PAGE_SIZE) ? NOR_FLASH_PAGE_SIZE : left;

        if (nor_flash_program_page(addr, p, n) != APP_OK)
        {
            return LFS_ERR_IO;
        }
        addr += n;
        p    += n;
        left -= n;
    }
    return 0;
}

static int fs_erase_cb(const struct lfs_config *c, lfs_block_t block)
{
    uint32_t addr = (uint32_t)block * c->block_size;

    if (nor_flash_erase_sector(addr) != APP_OK)
    {
        return LFS_ERR_IO;
    }
    return 0;
}

static int fs_sync_cb(const struct lfs_config *c)
{
    (void)c;
    return 0;
}

/* ---------------- 配置 ---------------- */
static const struct lfs_config s_cfg = {
    .read  = fs_read_cb,
    .prog  = fs_prog_cb,
    .erase = fs_erase_cb,
    .sync  = fs_sync_cb,

    .read_size      = FS_READ_SIZE,
    .prog_size      = FS_PROG_SIZE,
    .block_size     = FS_BLOCK_SIZE,
    .block_count    = FS_BLOCK_COUNT,
    .block_cycles   = FS_BLOCK_CYCLES,

    .cache_size     = FS_CACHE_SIZE,
    .lookahead_size = FS_LOOKAHEAD_SIZE,

    .read_buffer      = s_read_buf,
    .prog_buffer      = s_prog_buf,
    .lookahead_buffer = s_lookahead,
};

const struct lfs_config *fs_config(void)
{
    return &s_cfg;
}

/**
  * @brief  快速判断 flash 里是否已有 littlefs 超级块
  *
  *         littlefs 的超级块里存着文件系统名 "littlefs"(8 字节 tag)。
  *         没有它时(比如烧录前这片 flash 里是别的数据), lfs_mount 会去
  *         扫描尾链表, 4096 个块 × 多次读, 要几十秒才返回 —— 表现像死机。
  *         这里先读块 0/1 扫一遍, 2 ms 出结果, 没超级块就直接格式化。
  */
static bool fs_superblock_present(void)
{
    uint32_t blk;
    uint32_t i;

    for (blk = 0u; blk < 2u; blk++)
    {
        if (nor_flash_read(blk * FS_BLOCK_SIZE, s_scan_buf, FS_BLOCK_SIZE) != APP_OK)
        {
            return false;
        }
        for (i = 0u; (i + 8u) <= FS_BLOCK_SIZE; i++)
        {
            if ((s_scan_buf[i] == 'l') &&
                (memcmp(&s_scan_buf[i], "littlefs", 8u) == 0))
            {
                return true;
            }
        }
    }
    return false;
}

app_status_t fs_mount(bool allow_format)
{
    int  err;
    bool formatted;

    if (g_fs_mounted)
    {
        return APP_OK;
    }

    formatted = fs_superblock_present();

    if (formatted)
    {
        log_line("[FS] superblock found, mounting ...");
        err = lfs_mount(&g_lfs, &s_cfg);
        if (err == LFS_ERR_OK)
        {
            g_fs_mounted = true;
            log_line("[FS] mounted");
            return APP_OK;
        }
        log_line("[FS] mount failed (%d)", err);
        if (!allow_format)
        {
            return APP_ERROR;
        }
    }
    else
    {
        log_line("[FS] no superblock (flash not formatted yet)");
        if (!allow_format)
        {
            log_line("[FS] refusing to format in read-only mode");
            return APP_ERROR;
        }
    }

    log_line("[FS] formatting ...");
    err = lfs_format(&g_lfs, &s_cfg);
    if (err != LFS_ERR_OK)
    {
        log_line("[FS] format failed (%d)", err);
        return APP_ERROR;
    }

    log_line("[FS] format done, mounting ...");
    err = lfs_mount(&g_lfs, &s_cfg);
    if (err != LFS_ERR_OK)
    {
        log_line("[FS] mount after format failed (%d)", err);
        return APP_ERROR;
    }

    g_fs_mounted = true;
    log_line("[FS] mounted (fresh filesystem)");
    return APP_OK;
}

void fs_unmount(void)
{
    if (g_fs_mounted)
    {
        (void)lfs_unmount(&g_lfs);
        g_fs_mounted = false;
    }
}

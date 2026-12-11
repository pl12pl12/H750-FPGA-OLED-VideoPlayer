/**
  ******************************************************************************
  * @file    bootloader.c
  * @brief   涓插彛鐑у綍锛氭妸涓や釜鏂囦欢鍐欒繘 littlefs锛屽啀鍐欐竻鍗曞苟鍥炶鏍￠獙銆?  *
  *          YMODEM 鎸夋枃浠跺悕璺敱锛?  *            鍚嶅瓧鍚?"video"        -> /video.rle  (PackBits 鍘嬬缉甯ф祦)
  *            鍚嶅瓧鍚?"beat"         -> /beat.bin   (鑺傛媿琛?
  *          鍐欏畬涓や釜鏂囦欢鍚庣敓鎴?/manifest.bin锛圕RC32锛夛紝鍐嶆暣浣撳洖璇绘牎楠屻€?  ******************************************************************************
  */
#include "bootloader.h"

#include "app_config.h"
#include "crc32.h"
#include "fs_port.h"
#include "log.h"
#include "lfs.h"
#include "nor_flash.h"
#include "usart.h"
#include "ymodem.h"

#define BL_NAME_MAX      32u

static lfs_file_t s_file;
static bool       s_file_open = false;
static uint32_t   s_crc;                  /* 褰撳墠鏂囦欢 CRC 绱姞 */
static uint32_t   s_written;              /* 褰撳墠鏂囦欢宸插啓瀛楄妭 */
static char       s_name[BL_NAME_MAX];

/* 鏂囦欢鎵撳紑鍙傛暟锛氬叡鐢ㄩ潤鎬佺紦鍐诧紝閬垮厤 malloc */
static struct lfs_file_config s_file_cfg = {
    .buffer = NULL,        /* 鍦?open 鍓嶆寚鍚?g_fs_file_buf */
};

/**
  * @brief  鎶?USART1 鍒囧埌绾疆璇㈡ā寮?  */
static void uart_enter_polling_mode(void)
{
    HAL_UART_DMAStop(&huart1);
    __HAL_DMA_DISABLE(huart1.hdmarx);
    __HAL_UART_DISABLE_IT(&huart1, UART_IT_IDLE);

    huart1.Instance->ICR = USART_ICR_IDLECF | USART_ICR_ORECF
                         | USART_ICR_PECF  | USART_ICR_FECF;

    huart1.RxState = HAL_UART_STATE_READY;
    huart1.gState  = HAL_UART_STATE_READY;
}

static void uart_drain_rx(void)
{
    while ((huart1.Instance->ISR & USART_ISR_RXNE_RXFNE) != 0u)
    {
        (void)huart1.Instance->RDR;
    }
}

/**
  * @brief  YMODEM 钀界洏鍥炶皟锛氶『搴忓啓鍏ュ綋鍓嶆墦寮€鐨勬枃浠?  */
static app_status_t bl_writer(uint32_t offset, const uint8_t *data, uint32_t len, void *ctx)
{
    lfs_ssize_t n;

    (void)ctx;

    if (!s_file_open)
    {
        return APP_ERROR;
    }

    n = lfs_file_write(&g_lfs, &s_file, data, len);
    if (n != (lfs_ssize_t)len)
    {
        return APP_ERROR;
    }

    s_written += len;
    s_crc = crc32_feed(s_crc, data, len);
    return APP_OK;
}

/**
  * @brief  鎺ユ敹涓€涓枃浠跺埌鎸囧畾 lfs 璺緞
  */
static app_status_t bl_receive(const char *keyword, const char *path,
                               uint32_t *size_out, uint32_t *crc_out)
{
    app_status_t st;
    uint32_t     size = 0u;
    int          err;

    /* 鎵撳紑锛堣鐩栧啓锛?*/
    s_file_cfg.buffer = g_fs_file_buf;
    err = lfs_file_opencfg(&g_lfs, &s_file, path,
                           LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC,
                           &s_file_cfg);
    if (err != LFS_ERR_OK)
    {
        log_line("[BL] open %s failed (%d)", path, err);
        return APP_ERROR;
    }
    s_file_open = true;
    s_crc       = crc32_begin();
    s_written   = 0u;

    log_line("[BL] send file containing '%s' -> %s", keyword, path);

    st = ymodem_receive(bl_writer, NULL, &size, s_name, sizeof(s_name), keyword);

    /* 鍏抽棴锛歭ittlefs 鍦?close 鏃舵墠鎶婂厓鏁版嵁钀界洏 */
    err = lfs_file_close(&g_lfs, &s_file);
    s_file_open = false;

    *size_out = s_written;
    *crc_out  = crc32_end(s_crc);

    if (err != LFS_ERR_OK)
    {
        log_line("[BL] close %s failed (%d)", path, err);
        return APP_ERROR;
    }

    if (st == APP_OK)
    {
        log_line("[BL]   ok: %s, %u bytes", s_name, (unsigned)s_written);
    }
    else
    {
        log_line("[BL]   FAIL (status=%d, written=%u)", (int)st, (unsigned)s_written);
    }
    return st;
}

/**
  * @brief  鍥炶鏂囦欢骞堕噸绠?CRC
  */
static app_status_t bl_verify_file(const char *path, uint32_t expect_size,
                                   uint32_t expect_crc)
{
    static uint8_t buf[1024];          /* 闈欐€? 閬垮厤鍚冩帀 1KB 鏍?*/
    lfs_file_t f;
    uint32_t   crc = crc32_begin();
    uint32_t   total = 0u;
    lfs_ssize_t n;

    s_file_cfg.buffer = g_fs_file_buf;
    if (lfs_file_opencfg(&g_lfs, &f, path, LFS_O_RDONLY, &s_file_cfg) != LFS_ERR_OK)
    {
        return APP_ERROR;
    }

    for (;;)
    {
        n = lfs_file_read(&g_lfs, &f, buf, sizeof(buf));
        if (n < 0)
        {
            (void)lfs_file_close(&g_lfs, &f);
            return APP_ERROR;
        }
        if (n == 0)
        {
            break;
        }
        crc    = crc32_feed(crc, buf, (uint32_t)n);
        total += (uint32_t)n;
    }
    (void)lfs_file_close(&g_lfs, &f);

    crc = crc32_end(crc);
    return ((total == expect_size) && (crc == expect_crc)) ? APP_OK : APP_ERROR;
}

/**
  * @brief  鍐欐竻鍗?  */
static app_status_t bl_write_manifest(const fs_manifest_t *m)
{
    lfs_ssize_t n;

    s_file_cfg.buffer = g_fs_file_buf;
    if (lfs_file_opencfg(&g_lfs, &s_file, FS_PATH_MANIFEST,
                         LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC,
                         &s_file_cfg) != LFS_ERR_OK)
    {
        return APP_ERROR;
    }

    n = lfs_file_write(&g_lfs, &s_file, m, sizeof(*m));
    if (lfs_file_close(&g_lfs, &s_file) != LFS_ERR_OK)
    {
        return APP_ERROR;
    }
    return (n == (lfs_ssize_t)sizeof(*m)) ? APP_OK : APP_ERROR;
}

/**
  * @brief  鎵撳嵃鏂囦欢绯荤粺鍗犵敤
  */
static void bl_print_info(void)
{
    lfs_ssize_t     blocks_used;
    struct lfs_info info;

    blocks_used = lfs_fs_size(&g_lfs);
    if (blocks_used >= 0)
    {
        log_line("[FS] blocks used %d / %u", (int)blocks_used,
                 (unsigned)FS_BLOCK_COUNT);
    }

    if (lfs_stat(&g_lfs, FS_PATH_VIDEO, &info) == LFS_ERR_OK)
    {
        log_line("[FS] %s : %d bytes", FS_PATH_VIDEO, (int)info.size);
    }
    if (lfs_stat(&g_lfs, FS_PATH_BEAT, &info) == LFS_ERR_OK)
    {
        log_line("[FS] %s : %d bytes", FS_PATH_BEAT, (int)info.size);
    }
}

void bootloader_run(void)
{
    uint32_t     video_size = 0u;
    uint32_t     video_crc  = 0u;
    uint32_t     beat_size  = 0u;
    uint32_t     beat_crc   = 0u;
    fs_manifest_t meta;

    uart_enter_polling_mode();
    uart_drain_rx();

    log_line("");
    log_line("===== YMODEM Bootloader (littlefs) =====");

    if (fs_mount(true) != APP_OK)
    {
        log_line("[BL] filesystem mount failed");
        return;
    }
    log_line("[BL] filesystem mounted");

    uart_drain_rx();

    /* ---- 1/2 瑙嗛 (PackBits 鍘嬬缉娴? ---- */
    if (bl_receive("video", FS_PATH_VIDEO, &video_size, &video_crc) != APP_OK)
    {
        return;
    }

    /* ---- 2/2 鑺傛媿琛?---- */
    if (bl_receive("beat", FS_PATH_BEAT, &beat_size, &beat_crc) != APP_OK)
    {
        return;
    }

    /* ---- 鍐欐竻鍗?---- */
    meta.magic            = FS_MANIFEST_MAGIC;
    meta.version          = FS_MANIFEST_VERSION;
    meta.frame_count      = FRAME_COUNT;
    meta.video_size       = video_size;
    meta.video_crc        = video_crc;
    meta.beat_size        = beat_size;
    meta.beat_crc         = beat_crc;
    meta.beat_entry_bytes = BEAT_ENTRY_BYTES;

    if (bl_write_manifest(&meta) != APP_OK)
    {
        log_line("[BL] write manifest FAIL");
        return;
    }

    /* ---- 鍥炶鏍￠獙 ---- */
    log_line("[BL] verifying ...");

    if (bl_verify_file(FS_PATH_VIDEO, video_size, video_crc) == APP_OK)
    {
        log_line("[BL]   video CRC OK (%08X, %u B)", (unsigned)video_crc,
                 (unsigned)video_size);
    }
    else
    {
        log_line("[BL]   video CRC MISMATCH");
        return;
    }

    if (bl_verify_file(FS_PATH_BEAT, beat_size, beat_crc) == APP_OK)
    {
        log_line("[BL]   beat  CRC OK (%08X, %u B)", (unsigned)beat_crc,
                 (unsigned)beat_size);
    }
    else
    {
        log_line("[BL]   beat CRC MISMATCH");
        return;
    }

    bl_print_info();

    (void)lfs_unmount(&g_lfs);
    g_fs_mounted = false;

    log_line("[BL] ALL OK - %u B video + %u B beat", (unsigned)video_size,
             (unsigned)beat_size);
}


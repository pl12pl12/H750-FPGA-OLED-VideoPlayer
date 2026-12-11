/**
  ******************************************************************************
  * @file    video_player.c
  * @brief   播放器：littlefs 校验 -> 载入帧索引/节拍表 -> 按帧号取帧 -> SPI2 DMA。
  *
  *          控制信令全部来自每帧前的状态轮询（FPGA 上的 3 个按键）：
  *            短按快进/快退  -> 跳 ±90 帧
  *            长按快进        -> 2x / 4x 正放
  *            长按快退        -> 2x / 4x 倒放
  *            暂停键          -> 停止发帧（暂停中跳帧只刷新一帧画面）
  *
  *          /video.rle 带帧索引，所以正放/倒放/跳转都走同一套"按帧号取帧"逻辑。
  ******************************************************************************
  */
#include "video_player.h"

#include <string.h>

#include "app_config.h"
#include "crc32.h"
#include "fpga_link.h"
#include "fs_port.h"
#include "log.h"
#include "lfs.h"
#include "main.h"
#include "nor_flash.h"
#include "packbits.h"

/* 帧索引（RAM 里，26 KB），避免每帧去 flash 读索引 */
static uint32_t s_index[FRAME_COUNT];

/* 节拍表整表 */
static uint8_t  s_beat[BEAT_STORE_BYTES];

/* 当前发送用的一整包 */
static uint8_t  s_pkt[FRAME_PACKET_BYTES] __ALIGNED(32);

static lfs_file_t  s_video_file;
static pb_stream_t s_pb;
static bool        s_video_open = false;

static struct lfs_file_config s_file_cfg = {
    .buffer = NULL,        /* open 前指向 g_fs_file_buf */
};

/*----------------------------------------------------------------------------
 * 文件系统辅助
 *---------------------------------------------------------------------------*/
static app_status_t check_manifest(fs_manifest_t *m)
{
    lfs_file_t f;
    lfs_ssize_t n;

    s_file_cfg.buffer = g_fs_file_buf;
    if (lfs_file_opencfg(&g_lfs, &f, FS_PATH_MANIFEST, LFS_O_RDONLY,
                         &s_file_cfg) != LFS_ERR_OK)
    {
        log_line("[PLAY] no manifest -> flash not programmed");
        return APP_ERROR;
    }
    n = lfs_file_read(&g_lfs, &f, m, sizeof(*m));
    (void)lfs_file_close(&g_lfs, &f);

    if (n != (lfs_ssize_t)sizeof(*m))
    {
        log_line("[PLAY] manifest truncated");
        return APP_ERROR;
    }
    if ((m->magic != FS_MANIFEST_MAGIC) || (m->version != FS_MANIFEST_VERSION) ||
        (m->frame_count != FRAME_COUNT))
    {
        log_line("[PLAY] manifest mismatch");
        return APP_ERROR;
    }
    return APP_OK;
}

static app_status_t read_and_crc(const char *path, uint8_t *dst, uint32_t expect_size,
                                 uint32_t *crc_out)
{
    static uint8_t buf[1024];          /* 静态, 避免吃掉 1KB 栈 */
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
        if (n < 0) { (void)lfs_file_close(&g_lfs, &f); return APP_ERROR; }
        if (n == 0) break;
        if ((dst != NULL) && ((total + (uint32_t)n) <= expect_size))
        {
            (void)memcpy(&dst[total], buf, (uint32_t)n);
        }
        crc   = crc32_feed(crc, buf, (uint32_t)n);
        total += (uint32_t)n;
        if (total > expect_size) break;
    }
    (void)lfs_file_close(&g_lfs, &f);

    *crc_out = crc32_end(crc);
    return ((total == expect_size) ? APP_OK : APP_ERROR);
}

/**
  * @brief  校验 manifest + 节拍表 + 视频
  */
static app_status_t verify_flash(void)
{
    fs_manifest_t m;
    uint32_t      crc;

    if (check_manifest(&m) != APP_OK) return APP_ERROR;

    if (read_and_crc(FS_PATH_BEAT, s_beat, BEAT_STORE_BYTES, &crc) != APP_OK)
    {
        log_line("[PLAY] beat file FAIL");
        return APP_ERROR;
    }
    if (crc != m.beat_crc)
    {
        log_line("[PLAY] beat CRC mismatch %08X/%08X", (unsigned)crc, (unsigned)m.beat_crc);
        return APP_ERROR;
    }
    log_line("[PLAY] beat table OK (%u B)", (unsigned)BEAT_STORE_BYTES);

#if PLAYER_VERIFY_FULL
    if (read_and_crc(FS_PATH_VIDEO, NULL, m.video_size, &crc) != APP_OK)
    {
        log_line("[PLAY] video file FAIL");
        return APP_ERROR;
    }
    if (crc != m.video_crc)
    {
        log_line("[PLAY] video CRC mismatch %08X/%08X", (unsigned)crc, (unsigned)m.video_crc);
        return APP_ERROR;
    }
    log_line("[PLAY] video OK (%u B)", (unsigned)m.video_size);
#endif
    return APP_OK;
}

/**
  * @brief  打开视频并载入头部 + 帧索引
  */
static app_status_t load_video_index(void)
{
    uint8_t  hdr[VIDEO_HEADER_BYTES];
    lfs_ssize_t n;
    uint32_t magic, version, count, idx_off;

    s_file_cfg.buffer = g_fs_file_buf;
    if (lfs_file_opencfg(&g_lfs, &s_video_file, FS_PATH_VIDEO, LFS_O_RDONLY,
                         &s_file_cfg) != LFS_ERR_OK)
    {
        log_line("[PLAY] open %s FAIL", FS_PATH_VIDEO);
        return APP_ERROR;
    }
    s_video_open = true;

    n = lfs_file_read(&g_lfs, &s_video_file, hdr, VIDEO_HEADER_BYTES);
    if (n != (lfs_ssize_t)VIDEO_HEADER_BYTES)
    {
        log_line("[PLAY] video header truncated");
        return APP_ERROR;
    }

    magic   = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
              ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
    version = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) |
              ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
    count   = (uint32_t)hdr[8] | ((uint32_t)hdr[9] << 8) |
              ((uint32_t)hdr[10] << 16) | ((uint32_t)hdr[11] << 24);
    idx_off = (uint32_t)hdr[12] | ((uint32_t)hdr[13] << 8) |
              ((uint32_t)hdr[14] << 16) | ((uint32_t)hdr[15] << 24);

    if ((magic != VIDEO_MAGIC) || (version != VIDEO_VERSION) ||
        (count != FRAME_COUNT) || (idx_off != VIDEO_INDEX_OFFSET))
    {
        log_line("[PLAY] video format mismatch (magic=%08X ver=%u n=%u)",
                 (unsigned)magic, (unsigned)version, (unsigned)count);
        return APP_ERROR;
    }

    /* 载入索引（6573 x 4 = 26 KB） */
    if (lfs_file_seek(&g_lfs, &s_video_file, (lfs_soff_t)idx_off, LFS_SEEK_SET) < 0)
    {
        return APP_ERROR;
    }
    n = lfs_file_read(&g_lfs, &s_video_file, s_index, (lfs_size_t)(4u * FRAME_COUNT));
    if (n != (lfs_ssize_t)(4u * FRAME_COUNT))
    {
        log_line("[PLAY] index read FAIL (%d)", (int)n);
        return APP_ERROR;
    }

    log_line("[PLAY] index loaded (%u frames)", (unsigned)FRAME_COUNT);
    return APP_OK;
}

/**
  * @brief  解第 idx 帧到 pkt（含节拍字节）
  */
static app_status_t decode_frame(uint32_t idx, uint8_t *pkt)
{
    if ((idx >= FRAME_COUNT) || (!s_video_open))
    {
        return APP_ERROR;
    }
    if (lfs_file_seek(&g_lfs, &s_video_file, (lfs_soff_t)s_index[idx], LFS_SEEK_SET) < 0)
    {
        return APP_ERROR;
    }
    pb_reset(&s_pb, &s_video_file);
    if (pb_decode(&s_pb, pkt, FRAME_BYTES) != APP_OK)
    {
        return APP_ERROR;
    }

    pkt[FRAME_BYTES]      = s_beat[idx * BEAT_ENTRY_BYTES + 0u];
    pkt[FRAME_BYTES + 1u] = s_beat[idx * BEAT_ENTRY_BYTES + 1u];
    return APP_OK;
}

/**
  * @brief  精确按帧率节流
  *
  *         1000/30 = 33.33ms，用整数 33 会让实际帧率变成 30.3fps，
  *         整片(219s)会提前约 2 秒，看起来像"跳帧"。
  *         这里用"分数累加"：每帧累加 1000，除以 (30 × speed)，
  *         余数留到下一帧，平均周期精确等于 1000/(30×speed) ms。
  */
static void player_pace(uint32_t frame_start, uint32_t speed)
{
    static uint32_t pace_frac = 0u;

    uint32_t denom = FRAME_FPS * speed;      /* 30 / 60 / 120 */
    uint32_t period;
    uint32_t elapsed;

    pace_frac += 1000u;
    period     = pace_frac / denom;          /* 33,33,34... 交替 */
    pace_frac -= period * denom;

    elapsed = HAL_GetTick() - frame_start;
    if (elapsed < period)
    {
        HAL_Delay(period - elapsed);
    }
}

/*----------------------------------------------------------------------------
 * 主循环
 *---------------------------------------------------------------------------*/
void video_player_run(void)
{
    uint32_t idx = 0u;
    uint32_t speed = 1u;
    bool     reverse = false;
    bool     paused  = false;
    bool     last_paused = false;
    uint32_t last_rev = 0u;
    uint32_t last_speed = 1u;
    bool     ovr_warned = false;
    uint32_t sent_cnt = 0u;
    uint32_t stat_tick = HAL_GetTick();

    log_line("");
    log_line("===== Bad Apple Player (%u frames @%u fps, littlefs) =====",
             (unsigned)FRAME_COUNT, (unsigned)FRAME_FPS);

    if (fs_mount(false) != APP_OK)
    {
        log_line("[PLAY] filesystem mount FAILED");
        for (;;) { HAL_Delay(1000u); }
    }
    log_line("[PLAY] filesystem mounted");

    if (verify_flash() != APP_OK)
    {
        log_line("[PLAY] verification FAILED - playback stopped");
        for (;;) { HAL_Delay(1000u); }
    }

    if (load_video_index() != APP_OK)
    {
        log_line("[PLAY] video index FAILED");
        for (;;) { HAL_Delay(1000u); }
    }

    fpga_link_init();
    HAL_Delay(FPGA_BOOT_DELAY_MS);

    for (;;)
    {
        uint8_t  st;
        bool     evt_seek = false;
        uint32_t frame_start;
        uint32_t now_tick;

        /* ---- 轮询 FPGA 状态（同时清掉事件锁存） ---- */
        st = fpga_link_poll();

        /* 诊断: FPGA 报告丢帧(两块缓冲都占满时主机还发了包) */
        if (((st & FPGA_ST_OVERRUN) != 0u) && (!ovr_warned))
        {
            ovr_warned = true;
            log_line("[PLAY] FPGA overrun: a frame was dropped (check pacing)");
        }

        if ((st & FPGA_ST_EVT_FF) != 0u)
        {
            idx = (idx + SEEK_STEP_FRAMES) % FRAME_COUNT;
            evt_seek = true;
        }
        if ((st & FPGA_ST_EVT_RW) != 0u)
        {
            idx = (idx + FRAME_COUNT - SEEK_STEP_FRAMES) % FRAME_COUNT;
            evt_seek = true;
        }

        paused  = ((st & FPGA_ST_PAUSED) != 0u);
        reverse = ((st & FPGA_ST_REV) != 0u);
        speed   = 1u << ((st & FPGA_ST_SPEED_MASK) >> 5);

        if (paused != last_paused)
        {
            log_line(paused ? "[PLAY] paused" : "[PLAY] resumed");
            last_paused = paused;
        }
        if (reverse != (last_rev != 0u))
        {
            log_line(reverse ? "[PLAY] reverse play" : "[PLAY] forward play");
            last_rev = reverse ? 1u : 0u;
        }
        if (speed != last_speed)
        {
            log_line("[PLAY] speed %ux", (unsigned)speed);
            last_speed = speed;
        }
        if (evt_seek)
        {
            log_line("[PLAY] seek -> frame %u", (unsigned)idx);
        }

        /* ---- 暂停：只在发生跳转时刷新一帧，其余时间不发送 ---- */
        if (paused)
        {
            if (evt_seek && ((st & FPGA_ST_READY) != 0u))
            {
                if (decode_frame(idx, s_pkt) == APP_OK)
                {
                    (void)fpga_link_send_frame_dma(s_pkt, FRAME_PACKET_BYTES,
                                                   FPGA_SPI_TX_TIMEOUT_MS);
                }
            }
            HAL_Delay(FPGA_PAUSE_POLL_MS);
            continue;
        }

        /* ---- FPGA 忙就稍等 ---- */
        if ((st & FPGA_ST_READY) == 0u)
        {
            HAL_Delay(1u);
            continue;
        }

        frame_start = HAL_GetTick();

        if (decode_frame(idx, s_pkt) != APP_OK)
        {
            log_line("[PLAY] decode FAIL @%u", (unsigned)idx);
        }
        else if (fpga_link_send_frame_dma(s_pkt, FRAME_PACKET_BYTES,
                                          FPGA_SPI_TX_TIMEOUT_MS) != APP_OK)
        {
            log_line("[PLAY] spi FAIL @%u", (unsigned)idx);
        }

        /* ---- 前进：跳转的那一帧不推进；倒放时倒着走 ---- */
        if (!evt_seek)
        {
            if (reverse)
            {
                idx = (idx + FRAME_COUNT - 1u) % FRAME_COUNT;
            }
            else
            {
                idx = (idx + 1u) % FRAME_COUNT;
                if (idx == 0u)
                {
                    log_line("[PLAY] loop restart");
                }
            }
        }

        /* ---- 诊断: 每 300 帧报一次实际速率, 用来判断"少帧"是错觉还是真丢 ---- */
        sent_cnt++;
        if (sent_cnt >= 300u)
        {
            now_tick = HAL_GetTick();
            log_line("[PLAY] frame %u/%u  %u ms  %.1f fps",
                     (unsigned)idx, (unsigned)FRAME_COUNT,
                     (unsigned)(now_tick - stat_tick),
                     (float)sent_cnt * 1000.0f / (float)(now_tick - stat_tick));
            sent_cnt   = 0u;
            stat_tick  = now_tick;
        }

        player_pace(frame_start, speed);
    }
}

/**
  ******************************************************************************
  * @file    packbits.c
  * @brief   PackBits 解码器（配合帧索引：每次从指定偏移解一帧）。
  ******************************************************************************
  */
#include "packbits.h"

#include "fs_port.h"
#include "lfs.h"
#include "log.h"

/* littlefs 的全局句柄，在 fs_port.c 里定义 */
extern lfs_t g_lfs;

void pb_reset(pb_stream_t *s, const void *lfs_file)
{
    s->file = lfs_file;
    s->pos  = 0u;
    s->len  = 0u;
}

static bool pb_refill(pb_stream_t *s)
{
    lfs_ssize_t n = lfs_file_read(&g_lfs, (lfs_file_t *)s->file,
                                  s->buf, PB_IN_BUF_SIZE);

    if (n <= 0)
    {
        return false;
    }
    s->pos = 0u;
    s->len = (uint32_t)n;
    return true;
}

static bool pb_getc(pb_stream_t *s, uint8_t *c)
{
    if (s->pos >= s->len)
    {
        if (!pb_refill(s))
        {
            return false;
        }
    }
    *c = s->buf[s->pos++];
    return true;
}

app_status_t pb_decode(pb_stream_t *s, uint8_t *dst, uint32_t out_len)
{
    uint32_t o = 0u;
    uint8_t  ctrl;

    while (o < out_len)
    {
        if (!pb_getc(s, &ctrl))
        {
            return APP_ERROR;
        }

        if (ctrl < 0x80u)
        {
            uint32_t n = (uint32_t)ctrl + 1u;

            if ((o + n) > out_len)
            {
                return APP_ERROR;            /* 流被破坏 */
            }
            for (uint32_t i = 0u; i < n; i++)
            {
                if (!pb_getc(s, &dst[o + i]))
                {
                    return APP_ERROR;
                }
            }
            o += n;
        }
        else if (ctrl > 0x80u)
        {
            uint32_t n = 257u - (uint32_t)ctrl;
            uint8_t  b;

            if ((o + n) > out_len)
            {
                return APP_ERROR;
            }
            if (!pb_getc(s, &b))
            {
                return APP_ERROR;
            }
            for (uint32_t i = 0u; i < n; i++)
            {
                dst[o + i] = b;
            }
            o += n;
        }
        /* 0x80: 跳过 */
    }

    return APP_OK;
}

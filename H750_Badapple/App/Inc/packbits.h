/**
  ******************************************************************************
  * @file    packbits.h
  * @brief   逐帧 PackBits 解码（配合带索引的 /video.rle）。
  *
  *          文件里有帧索引，所以这里改成"按帧号随机访问"：
  *            1) lfs_file_seek 到该帧在文件中的偏移
  *            2) pb_reset 清掉输入缓冲
  *            3) pb_decode 解出一帧
  *
  *          编码格式（逐帧独立）：
  *            0x00..0x7F  后跟 (n+1) 个 literal 字节   (1..128)
  *            0x81..0xFF  后跟 1 个字节, 重复 (257-n) 次 (2..128)
  *            0x80        跳过
  ******************************************************************************
  */
#ifndef PACKBITS_H
#define PACKBITS_H

#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_IN_BUF_SIZE   256u

typedef struct
{
    const void *file;         /* lfs_file_t* */
    uint8_t     buf[PB_IN_BUF_SIZE];
    uint32_t    pos;
    uint32_t    len;
} pb_stream_t;

/** 绑定文件并清空输入缓冲（调用前请先 lfs_file_seek 到帧起点） */
void pb_reset(pb_stream_t *s, const void *lfs_file);

/** 解码一帧到 dst(长度 out_len)。失败返回 APP_ERROR */
app_status_t pb_decode(pb_stream_t *s, uint8_t *dst, uint32_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* PACKBITS_H */

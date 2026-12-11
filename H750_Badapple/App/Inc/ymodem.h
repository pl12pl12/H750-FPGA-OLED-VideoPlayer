/**
  ******************************************************************************
  * @file    ymodem.h
  * @brief   YMODEM-128 接收端（CRC16 模式），支持按文件名挑选目标。
  ******************************************************************************
  */
#ifndef YMODEM_H
#define YMODEM_H

#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 数据落盘回调：offset 为文件内偏移（从 0 开始），返回 APP_OK 才会回 ACK */
typedef app_status_t (*ymodem_writer_t)(uint32_t offset,
                                        const uint8_t *data,
                                        uint32_t len,
                                        void *ctx);

/**
  * @brief  等待并接收一个 YMODEM 文件
  * @param  writer        数据写入回调（可为 NULL，此时只接收不写入）
  * @param  ctx           透传给 writer
  * @param  file_size_out 文件名包里解析出的文件长度（可为 NULL）
  * @param  name_out      收到的文件名（可为 NULL）
  * @param  name_max      name_out 缓冲区字节数
  * @param  name_keyword  非 NULL 时要求文件名包含该子串(忽略大小写)，
  *                       不匹配则发 CAN 中止，且**不会写入任何数据**
  * @retval APP_OK 完整收完；APP_ERROR 取消/名字不符/写失败；APP_TIMEOUT 超时
  */
app_status_t ymodem_receive(ymodem_writer_t writer, void *ctx,
                            uint32_t *file_size_out,
                            char *name_out, uint32_t name_max,
                            const char *name_keyword);

#ifdef __cplusplus
}
#endif

#endif /* YMODEM_H */

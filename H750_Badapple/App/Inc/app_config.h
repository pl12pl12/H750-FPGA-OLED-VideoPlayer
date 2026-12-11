/**
  ******************************************************************************
  * @file    app_config.h
  * @brief   应用层统一配置：编译目标、画面格式、超时参数。
  *
  *          存储已改为 littlefs（见 fs_port.h），文件：
  *            /video.rle   PackBits 压缩的帧流（1.01 MB，5573? 见下）
  *            /beat.bin    节拍表（13 148 B）
  *            /manifest.bin 校验信息（CRC32 等）
  ******************************************************************************
  */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*========================= 编译目标 =========================*/
#if defined(APP_TARGET_BOOTLOADER) && defined(APP_TARGET_PLAYER)
#error "APP_TARGET_BOOTLOADER 与 APP_TARGET_PLAYER 不能同时定义"
#endif

#if !defined(APP_TARGET_BOOTLOADER) && !defined(APP_TARGET_PLAYER)
#error "请在 Keil target 的 Define 中选择 APP_TARGET_BOOTLOADER 或 APP_TARGET_PLAYER"
#endif

/*========================= 通用返回码 =========================*/
typedef enum
{
    APP_OK      = 0,
    APP_ERROR   = 1,
    APP_TIMEOUT = 2
} app_status_t;

/*========================= 画面 / 包格式 =========================
 * 视频帧: 1024 字节 = 8 页 x 128 列, 1bpp, MSB 在上
 * SPI 一包 = 1024 视频字节 + 2 节拍字节:
 *   [1024] 亮度 0..255  -> PWM 占空比
 *   [1025] 相位 0..3    -> 当前点亮的 LED 编号
 */
#define FRAME_WIDTH             128u
#define FRAME_HEIGHT            64u
#define FRAME_BYTES             1024u
#define FRAME_COUNT             6573u
#define FRAME_FPS               30u
#define FRAME_PERIOD_MS         (1000u / FRAME_FPS)

#define FRAME_BEAT_BYTES        2u
#define FRAME_PACKET_BYTES      (FRAME_BYTES + FRAME_BEAT_BYTES)   /* 1026 */

/* 节拍表: 每帧 2 字节(亮度, 相位)；文件有 6574 项，只播前 6573 项 */
#define BEAT_COUNT              FRAME_COUNT
#define BEAT_ENTRY_BYTES        2u
#define BEAT_FILE_COUNT         6574u
#define BEAT_STORE_BYTES        (BEAT_FILE_COUNT * BEAT_ENTRY_BYTES)   /* 13148 */

/*========================= 视频文件格式 =========================
 * /video.rle 头部（小端）：
 *   0..3  "VRLE"   4..7  version
 *   8..11 frame_count   12..15 index_offset(=16)
 *   16..  索引 frame_count x u32（每帧数据绝对偏移）
 *   之后  逐帧 PackBits 数据
 */
#define VIDEO_MAGIC             0x454C5256ul   /* V R L E (小端) */
#define VIDEO_VERSION           1u
#define VIDEO_HEADER_BYTES      16u
#define VIDEO_INDEX_OFFSET      16u

/* 快进/快退步长：3s 在 30fps */
#define SEEK_STEP_FRAMES        90u

/* 倍速 1x/2x/4x 对应的每帧周期(ms) */
#define SPEED_PERIOD_MS(s)      ((1000u / FRAME_FPS) / (s))

/*========================= QSPI 访问 =========================*/
#define QSPI_XIP_BASE           0x90000000ul
#define QSPI_FAST_READ_DUMMY    8u
#define QSPI_CMD_TIMEOUT_MS     100u
#define QSPI_READY_TIMEOUT_MS   1000u

/*========================= 播放器 =========================*/
#define PLAYER_PACING_ENABLE        1
#define PLAYER_LOG_EVERY_N_FRAMES   300u
#define PLAYER_VERIFY_FULL          1       /* 1 = 启动校验整片(约 0.3s) */

/*========================= FPGA 握手 =========================*/
#define FPGA_FRAME_DONE_TIMEOUT_MS  (2u * FRAME_PERIOD_MS)
#define FPGA_SPI_TX_TIMEOUT_MS      5000u
#define FPGA_BOOT_DELAY_MS          100u
#define FPGA_PAUSE_POLL_MS          10u

#ifdef __cplusplus
}
#endif

#endif /* APP_CONFIG_H */

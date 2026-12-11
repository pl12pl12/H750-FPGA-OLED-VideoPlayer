/**
  ******************************************************************************
  * @file    video_player.h
  * @brief   播放器：从 QSPI Flash 读帧 -> SPI2 TX DMA 推给 FPGA OLED。
  *
  *          对应 Keil target "Player"（Define: APP_TARGET_PLAYER）。
  ******************************************************************************
  */
#ifndef VIDEO_PLAYER_H
#define VIDEO_PLAYER_H

#ifdef __cplusplus
extern "C" {
#endif

/** 阻塞运行，不返回 */
void video_player_run(void);

#ifdef __cplusplus
}
#endif

#endif /* VIDEO_PLAYER_H */

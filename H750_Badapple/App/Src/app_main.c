/**
  ******************************************************************************
  * @file    app_main.c
  * @brief   应用入口分派：Bootloader 目标 / Player 目标。
  *
  *          本文件在两个 target 里都会被编译，具体走哪条分支由 target 的
  *          宏 APP_TARGET_BOOTLOADER / APP_TARGET_PLAYER 决定，另一个分支
  *          不会参与链接（对应 .c 也不在该 target 的文件列表里）。
  ******************************************************************************
  */
#include "app_main.h"

#include "app_config.h"
#include "gpio.h"
#include "main.h"

#if defined(APP_TARGET_BOOTLOADER)
#include "bootloader.h"
#else
#include "video_player.h"
#endif

void app_main(void)
{
    /* CubeMX 把 SPI2_CS 初始化成低电平，这里先把它释放成空闲高电平 */
    HAL_GPIO_WritePin(SPI2_CS_GPIO_Port, SPI2_CS_Pin, GPIO_PIN_SET);

    HAL_Delay(100u);

#if defined(APP_TARGET_BOOTLOADER)
    bootloader_run();
#else
    video_player_run();
#endif

    for (;;)
    {
    }
}

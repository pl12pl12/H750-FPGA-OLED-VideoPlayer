/**
  ******************************************************************************
  * @file    app_main.h
  * @brief   应用入口：由 main.c 在完成 CubeMX 外设初始化后调用。
  ******************************************************************************
  */
#ifndef APP_MAIN_H
#define APP_MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/** 按编译目标分派到 Bootloader 或 Player，不返回 */
void app_main(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_MAIN_H */

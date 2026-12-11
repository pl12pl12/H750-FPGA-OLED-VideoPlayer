/**
  ******************************************************************************
  * @file    log.c
  * @brief   USART1 阻塞式日志输出。
  ******************************************************************************
  */
#include "log.h"

#include <stdarg.h>
#include <stdio.h>

#include "usart.h"

#define LOG_BUF_SIZE   128u

static void log_vprintf(const char *fmt, va_list ap)
{
    char    buf[LOG_BUF_SIZE];
    int     len;

    len = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (len > 0)
    {
        if (len > (int)sizeof(buf) - 1)
        {
            len = (int)sizeof(buf) - 1;
        }
        (void)HAL_UART_Transmit(&huart1, (uint8_t *)buf, (uint16_t)len, HAL_MAX_DELAY);
    }
}

void log_printf(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    log_vprintf(fmt, ap);
    va_end(ap);
}

void log_line(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    log_vprintf(fmt, ap);
    va_end(ap);
    log_printf("\r\n");
}

void log_hex(const char *tag, const uint8_t *data, uint32_t len)
{
    uint32_t i;

    if ((tag != NULL) && (tag[0] != '\0'))
    {
        log_printf("%s: ", tag);
    }

    for (i = 0; i < len; i++)
    {
        log_printf("%02X ", data[i]);
    }
    log_printf("\r\n");
}

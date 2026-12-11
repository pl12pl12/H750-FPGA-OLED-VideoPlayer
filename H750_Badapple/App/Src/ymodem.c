/**
  ******************************************************************************
  * @file    ymodem.c
  * @brief   YMODEM-128 接收端实现（直接读写 USART 寄存器，走轮询）。
  ******************************************************************************
  */
#include "ymodem.h"

#include "log.h"
#include "usart.h"

/*---------------- 协议常量 ----------------*/
#define YM_SOH                  0x01u
#define YM_EOT                  0x04u
#define YM_ACK                  0x06u
#define YM_NAK                  0x15u
#define YM_CAN                  0x18u
#define YM_C                    0x43u   /* 'C'：请求 CRC16 模式 */
#define YM_PKT_SIZE             128u

#define YM_HEADER_TIMEOUT_MS    30000u
#define YM_PACKET_TIMEOUT_MS    3000u

/**
  * @brief  XMODEM/YMODEM CRC16：poly 0x1021，init 0x0000，不反射、不异或
  */
static uint16_t ym_crc16(const uint8_t *data, uint32_t len)
{
    uint16_t crc = 0x0000u;
    uint32_t i;
    uint8_t  bit;

    for (i = 0; i < len; i++)
    {
        crc ^= (uint16_t)data[i] << 8;
        for (bit = 0; bit < 8u; bit++)
        {
            crc = (crc & 0x8000u) ? ((uint16_t)((crc << 1) ^ 0x1021u)) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void ym_send(uint8_t b)
{
    while ((huart1.Instance->ISR & USART_ISR_TXE_TXFNF) == 0u)
    {
    }
    huart1.Instance->TDR = b;
}

static app_status_t ym_recv(uint8_t *buf, uint32_t n, uint32_t timeout_ms)
{
    uint32_t i;
    uint32_t start = HAL_GetTick();

    for (i = 0; i < n; i++)
    {
        while ((huart1.Instance->ISR & USART_ISR_RXNE_RXFNE) == 0u)
        {
            if ((HAL_GetTick() - start) > timeout_ms)
            {
                log_line("[YM] recv timeout got=%u/%u", (unsigned)i, (unsigned)n);
                return APP_TIMEOUT;
            }
        }
        buf[i] = (uint8_t)(huart1.Instance->RDR & 0xFFu);
    }
    return APP_OK;
}

/**
  * @brief  文件名包："filename\0<size_octal>\0..."
  */
static uint32_t ym_parse_file_size(const uint8_t *data)
{
    uint32_t i = 0u;
    uint32_t size = 0u;

    while ((i < YM_PKT_SIZE) && (data[i] != 0u)) { i++; }
    i++;
    while ((i < YM_PKT_SIZE) && (data[i] >= '0') && (data[i] <= '7'))
    {
        size = (size << 3) + (uint32_t)(data[i] - '0');
        i++;
    }
    return size;
}

/**
  * @brief  把文件名拷到 name_out（截断到 name_max-1）
  */
static void ym_copy_name(const uint8_t *data, char *name_out, uint32_t name_max)
{
    uint32_t i = 0u;

    if ((name_out == NULL) || (name_max == 0u))
    {
        return;
    }
    while ((i < YM_PKT_SIZE) && (data[i] != 0u) && (i < (name_max - 1u)))
    {
        name_out[i] = (char)data[i];
        i++;
    }
    name_out[i] = '\0';
}

/**
  * @brief  忽略大小写的子串查找
  */
static bool ym_name_contains(const char *name, const char *keyword)
{
    uint32_t i;
    uint32_t j;

    if ((name == NULL) || (keyword == NULL))
    {
        return true;
    }

    for (i = 0u; name[i] != '\0'; i++)
    {
        for (j = 0u; keyword[j] != '\0'; j++)
        {
            char a = name[i + j];
            char b = keyword[j];

            if (a >= 'A' && a <= 'Z') { a = (char)(a + 32); }
            if (b >= 'A' && b <= 'Z') { b = (char)(b + 32); }
            if (a == '\0' || a != b) { break; }
        }
        if (keyword[j] == '\0') { return true; }
    }
    return false;
}

app_status_t ymodem_receive(ymodem_writer_t writer, void *ctx,
                            uint32_t *file_size_out,
                            char *name_out, uint32_t name_max,
                            const char *name_keyword)
{
    uint8_t  pkt[YM_PKT_SIZE + 5u];             /* [SOH][seq][~seq][128B][CRC16] */
    uint8_t  b;
    uint8_t  seq_exp   = 1u;
    bool     first_pkt = true;
    uint16_t crc_recv;
    uint16_t crc_calc;
    uint32_t file_size = 0u;
    uint32_t written   = 0u;
    uint32_t n;

    if (file_size_out != NULL) { *file_size_out = 0u; }
    if ((name_out != NULL) && (name_max > 0u)) { name_out[0] = '\0'; }

    ym_send(YM_C);                              /* 请求 CRC16 模式 */

    for (;;)
    {
        if (ym_recv(&b, 1u, YM_HEADER_TIMEOUT_MS) != APP_OK)
        {
            log_line("[YM] header timeout, resend C");
            ym_send(YM_C);
            continue;
        }

        if (b == YM_CAN)
        {
            log_line("[YM] cancelled by sender");
            return APP_ERROR;
        }
        if (b == YM_EOT)
        {
            ym_send(YM_ACK);
            break;
        }
        if (b != YM_SOH)
        {
            continue;                           /* 线路噪声丢弃 */
        }

        if (ym_recv(&pkt[1], YM_PKT_SIZE + 4u, YM_PACKET_TIMEOUT_MS) != APP_OK)
        {
            ym_send(YM_NAK);
            continue;
        }
        pkt[0] = YM_SOH;

        if ((uint8_t)(pkt[1] + pkt[2]) != 0xFFu)
        {
            log_line("[YM] ERR seq %u+%u", (unsigned)pkt[1], (unsigned)pkt[2]);
            ym_send(YM_NAK);
            continue;
        }

        crc_recv = (uint16_t)(((uint16_t)pkt[YM_PKT_SIZE + 3u] << 8) | pkt[YM_PKT_SIZE + 4u]);
        crc_calc = ym_crc16(&pkt[3], YM_PKT_SIZE);
        if (crc_recv != crc_calc)
        {
            log_line("[YM] ERR crc recv=%04X calc=%04X",
                     (unsigned)crc_recv, (unsigned)crc_calc);
            ym_send(YM_NAK);
            continue;
        }

        if (first_pkt)
        {
            file_size = ym_parse_file_size(&pkt[3]);
            ym_copy_name(&pkt[3], name_out, name_max);
            first_pkt = false;
            seq_exp   = 1u;
            log_line("[YM] file=\"%s\" size=%u",
                     (name_out != NULL) ? name_out : "?", (unsigned)file_size);

            /* 文件名不符: 立刻中止, 数据一个字都不会写 */
            if (!ym_name_contains(name_out, name_keyword))
            {
                log_line("[YM] unexpected file, abort");
                ym_send(YM_CAN);
                ym_send(YM_CAN);
                return APP_ERROR;
            }

            ym_send(YM_ACK);
            continue;
        }

        if (pkt[1] != seq_exp)
        {
            ym_send(YM_NAK);
            continue;
        }

        n = 0u;
        if (written < file_size)
        {
            n = ((file_size - written) > YM_PKT_SIZE) ? YM_PKT_SIZE : (file_size - written);
        }

        if (n > 0u)
        {
            if ((writer != NULL) && (writer(written, &pkt[3], n, ctx) != APP_OK))
            {
                ym_send(YM_NAK);
                continue;
            }
            written += n;
        }

        seq_exp++;
        ym_send(YM_ACK);
    }

    if (file_size_out != NULL) { *file_size_out = file_size; }
    log_line("[YM] DONE written=%u", (unsigned)written);

    return (written == file_size) ? APP_OK : APP_ERROR;
}

/**
  ******************************************************************************
  * @file    crc32.c
  * @brief   CRC32 实现（16 项半字节查表，只占 64 字节常量）。
  ******************************************************************************
  */
#include "crc32.h"

/* 反射 CRC32（poly 0xEDB88320）的半字节表 */
static const uint32_t s_nibble[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
    0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
    0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
};

uint32_t crc32_begin(void)
{
    return 0xFFFFFFFFu;
}

uint32_t crc32_feed(uint32_t crc, const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    while (len-- > 0u)
    {
        crc ^= (uint32_t)(*p++);
        crc = (crc >> 4) ^ s_nibble[crc & 0x0Fu];
        crc = (crc >> 4) ^ s_nibble[crc & 0x0Fu];
    }
    return crc;
}

uint32_t crc32_end(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFu;
}

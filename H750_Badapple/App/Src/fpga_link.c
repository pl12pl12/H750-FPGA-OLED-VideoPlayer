/**
  ******************************************************************************
  * @file    fpga_link.c
  * @brief   SPI2 <-> FPGA：状态轮询 + 帧传输。
  ******************************************************************************
  */
#include "fpga_link.h"

#include "main.h"
#include "spi.h"

static volatile bool s_tx_done  = false;
static volatile bool s_tx_error = false;

/**
  * @brief  DMA 发送前把数据从 D-Cache 清到 SRAM（D-cache 现在没开，留作保险）
  */
static void fpga_link_cache_clean(const void *data, uint32_t len)
{
#if defined(SCB_CCR_DC_Msk)
    if ((SCB->CCR & SCB_CCR_DC_Msk) != 0u)
    {
        SCB_CleanDCache_by_Addr((uint32_t *)(uintptr_t)data, (int32_t)len);
    }
#else
    (void)data;
    (void)len;
#endif
}

static void fpga_link_cs(bool asserted)
{
    HAL_GPIO_WritePin(SPI2_CS_GPIO_Port, SPI2_CS_Pin, asserted ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

void fpga_link_init(void)
{
    /* CS 空闲为高。PB14 保持 CubeMX 配好的 SPI2_MISO，不再改成 GPIO */
    fpga_link_cs(false);
    s_tx_done  = false;
    s_tx_error = false;
}

uint8_t fpga_link_poll(void)
{
    uint8_t tx = 0x00u;
    uint8_t rx = 0x00u;

    fpga_link_cs(true);
    if (HAL_SPI_TransmitReceive(&hspi2, &tx, &rx, 1u, 100u) != HAL_OK)
    {
        fpga_link_cs(false);
        return 0u;                      /* 失败按"不就绪"处理 */
    }
    fpga_link_cs(false);

    return rx;
}

app_status_t fpga_link_send_frame_blocking(const uint8_t *data, uint32_t len, uint32_t timeout_ms)
{
    if ((data == NULL) || (len == 0u))
    {
        return APP_ERROR;
    }

    fpga_link_cs(true);
    if (HAL_SPI_Transmit(&hspi2, (uint8_t *)data, (uint16_t)len, timeout_ms) != HAL_OK)
    {
        fpga_link_cs(false);
        (void)HAL_SPI_Abort(&hspi2);
        return APP_ERROR;
    }
    fpga_link_cs(false);

    return APP_OK;
}

app_status_t fpga_link_send_frame_dma(const uint8_t *data, uint32_t len, uint32_t timeout_ms)
{
    uint32_t start;

    if ((data == NULL) || (len == 0u))
    {
        return APP_ERROR;
    }

    s_tx_done  = false;
    s_tx_error = false;

    fpga_link_cache_clean(data, len);

    fpga_link_cs(true);
    if (HAL_SPI_Transmit_DMA(&hspi2, (uint8_t *)data, (uint16_t)len) != HAL_OK)
    {
        fpga_link_cs(false);
        (void)HAL_SPI_Abort(&hspi2);
        return APP_ERROR;
    }

    start = HAL_GetTick();
    while ((!s_tx_done) && (!s_tx_error))
    {
        if ((HAL_GetTick() - start) > timeout_ms)
        {
            (void)HAL_SPI_Abort(&hspi2);
            fpga_link_cs(false);
            return APP_TIMEOUT;
        }
    }

    if (s_tx_error)
    {
        (void)HAL_SPI_Abort(&hspi2);
        return APP_ERROR;
    }

    return APP_OK;
}

/*---------------- HAL 回调 ----------------*/
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi->Instance == SPI2)
    {
        fpga_link_cs(false);
        s_tx_done = true;
    }
}

void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi->Instance == SPI2)
    {
        fpga_link_cs(false);
        s_tx_error = true;
        s_tx_done  = true;
    }
}

/**
  ******************************************************************************
  * @file    nor_flash.c
  * @brief   QSPI NOR Flash 底层驱动（1-1-1）。
  *
  *          命令参数沿用原工程实测值，勿随意改动：页编程/扇区擦除后都必须
  *          轮询 SR1.BUSY 直到 Flash 空闲。
  ******************************************************************************
  */
#include "nor_flash.h"

#include <string.h>

#include "quadspi.h"

/**
  * @brief  填充所有命令的公共字段，调用者只改自己关心的项
  */
static void nor_cmd_defaults(QSPI_CommandTypeDef *cmd)
{
    memset(cmd, 0, sizeof(*cmd));

    cmd->InstructionMode   = QSPI_INSTRUCTION_1_LINE;
    cmd->AddressMode       = QSPI_ADDRESS_NONE;
    cmd->AlternateByteMode = QSPI_ALTERNATE_BYTES_NONE;
    cmd->DataMode          = QSPI_DATA_NONE;
    cmd->DummyCycles       = 0;
    cmd->NbData            = 0;
    cmd->DdrMode           = QSPI_DDR_MODE_DISABLE;
    cmd->DdrHoldHalfCycle  = QSPI_DDR_HHC_ANALOG_DELAY;
    cmd->SIOOMode          = QSPI_SIOO_INST_EVERY_CMD;
}

app_status_t nor_flash_wait_ready(uint32_t timeout_ms)
{
    QSPI_CommandTypeDef cmd;
    uint8_t  sr;
    uint32_t start;

    nor_cmd_defaults(&cmd);
    cmd.Instruction = 0x05;                     /* Read Status Register 1 */
    cmd.DataMode    = QSPI_DATA_1_LINE;
    cmd.NbData      = 1;

    start = HAL_GetTick();
    while ((HAL_GetTick() - start) <= timeout_ms)
    {
        if (HAL_QSPI_Command(&hqspi, &cmd, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
        {
            return APP_ERROR;
        }
        if (HAL_QSPI_Receive(&hqspi, &sr, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
        {
            return APP_ERROR;
        }
        if ((sr & 0x01u) == 0u)                 /* BUSY = 0，空闲 */
        {
            return APP_OK;
        }
    }

    return APP_TIMEOUT;
}

app_status_t nor_flash_write_enable(void)
{
    QSPI_CommandTypeDef cmd;

    nor_cmd_defaults(&cmd);
    cmd.Instruction = 0x06;                     /* Write Enable */

    if (HAL_QSPI_Command(&hqspi, &cmd, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    return APP_OK;
}

app_status_t nor_flash_erase_sector(uint32_t addr)
{
    QSPI_CommandTypeDef cmd;

    if (nor_flash_write_enable() != APP_OK)
    {
        return APP_ERROR;
    }

    nor_cmd_defaults(&cmd);
    cmd.Instruction = 0x20;                     /* Sector Erase 4KB */
    cmd.AddressMode = QSPI_ADDRESS_1_LINE;
    cmd.AddressSize = QSPI_ADDRESS_24_BITS;
    cmd.Address     = addr;

    if (HAL_QSPI_Command(&hqspi, &cmd, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    return nor_flash_wait_ready(QSPI_READY_TIMEOUT_MS);
}

app_status_t nor_flash_erase_range(uint32_t addr, uint32_t len)
{
    uint32_t sectors = (len + NOR_FLASH_SECTOR_SIZE - 1u) / NOR_FLASH_SECTOR_SIZE;
    uint32_t i;

    for (i = 0; i < sectors; i++)
    {
        if (nor_flash_erase_sector(addr + (i * NOR_FLASH_SECTOR_SIZE)) != APP_OK)
        {
            return APP_ERROR;
        }
    }
    return APP_OK;
}

app_status_t nor_flash_program_page(uint32_t addr, const uint8_t *data, uint32_t len)
{
    QSPI_CommandTypeDef cmd;

    if ((data == NULL) || (len == 0u) || (len > NOR_FLASH_PAGE_SIZE))
    {
        return APP_ERROR;
    }

    if (nor_flash_write_enable() != APP_OK)
    {
        return APP_ERROR;
    }

    nor_cmd_defaults(&cmd);
    cmd.Instruction = 0x02;                     /* Page Program */
    cmd.AddressMode = QSPI_ADDRESS_1_LINE;
    cmd.AddressSize = QSPI_ADDRESS_24_BITS;
    cmd.Address     = addr;
    cmd.DataMode    = QSPI_DATA_1_LINE;
    cmd.NbData      = len;

    if (HAL_QSPI_Command(&hqspi, &cmd, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    if (HAL_QSPI_Transmit(&hqspi, (uint8_t *)data, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    return nor_flash_wait_ready(QSPI_READY_TIMEOUT_MS);
}

app_status_t nor_flash_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    QSPI_CommandTypeDef cmd;

    if ((buf == NULL) || (len == 0u))
    {
        return APP_ERROR;
    }

    nor_cmd_defaults(&cmd);
    cmd.Instruction = 0x03;                     /* Read Data (1-1-1) */
    cmd.AddressMode = QSPI_ADDRESS_1_LINE;
    cmd.AddressSize = QSPI_ADDRESS_24_BITS;
    cmd.Address     = addr;
    cmd.DataMode    = QSPI_DATA_1_LINE;
    cmd.NbData      = len;

    if (HAL_QSPI_Command(&hqspi, &cmd, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    if (HAL_QSPI_Receive(&hqspi, buf, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    return APP_OK;
}

app_status_t nor_flash_read_quad(uint32_t addr, uint8_t *buf, uint32_t len, uint8_t dummy_cycles)
{
    QSPI_CommandTypeDef cmd;

    if ((buf == NULL) || (len == 0u))
    {
        return APP_ERROR;
    }

    nor_cmd_defaults(&cmd);
    cmd.Instruction = 0x6B;                     /* Fast Read Quad Output (1-1-4) */
    cmd.AddressMode = QSPI_ADDRESS_1_LINE;
    cmd.AddressSize = QSPI_ADDRESS_24_BITS;
    cmd.Address     = addr;
    cmd.DataMode    = QSPI_DATA_4_LINES;
    cmd.DummyCycles = dummy_cycles;
    cmd.NbData      = len;

    if (HAL_QSPI_Command(&hqspi, &cmd, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    if (HAL_QSPI_Receive(&hqspi, buf, QSPI_CMD_TIMEOUT_MS) != HAL_OK)
    {
        return APP_ERROR;
    }
    return APP_OK;
}

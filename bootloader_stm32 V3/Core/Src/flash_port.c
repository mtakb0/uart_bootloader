#include "firmware_store.h"
#include "main.h"
#include <string.h>

const uint8_t *Store_Read(uint32_t address)
{
    return (const uint8_t *)address;
}

bool Store_ErasePage(uint32_t address)
{
    FLASH_EraseInitTypeDef erase_init;
    uint32_t page_error;

    erase_init.TypeErase   = FLASH_TYPEERASE_PAGES;
    erase_init.PageAddress = address;
    erase_init.NbPages     = 1;

    HAL_FLASH_Unlock();
    HAL_StatusTypeDef status = HAL_FLASHEx_Erase(&erase_init, &page_error);
    HAL_FLASH_Lock();

    return (status == HAL_OK);
}

bool Store_Program(uint32_t address, const uint8_t *data, uint32_t size)
{
    HAL_FLASH_Unlock();

    bool ok = true;
    for (uint32_t i = 0; i < size; i += 4)
    {
        uint32_t word = 0xFFFFFFFF;
        uint32_t remaining = size - i;
        uint32_t copy_len = (remaining < 4) ? remaining : 4;
        memcpy(&word, data + i, copy_len);

        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, address + i, word) != HAL_OK)
        {
            ok = false;
            break;
        }
    }

    HAL_FLASH_Lock();
    return ok;
}

#include "bootloader.h"
#include "firmware_store.h"
#include <string.h>

#define SIG_HANDSHAKE_REQ      0x55
#define SIG_HANDSHAKE_ACK      0x9A
#define HANDSHAKE_TIMEOUT_MS   10000
#define HANDSHAKE_POLL_MS      100
#define FLUSH_TIMEOUT_MS       20

#define CMD_FW_SIZE             0x10
#define CMD_FW_SIZE_ACK         0x11
#define CMD_FW_SIZE_NACK        0x12

#define CMD_FW_DATA          0x20
#define CMD_ACK               0x21
#define CMD_NACK              0x22

#define ERR_CRC_MISMATCH      0x01
#define ERR_FLASH_WRITE_FAIL  0x02
#define ERR_SEQUENCE          0x03

#define CHUNK_SIZE                256UL

#define CMD_FW_END           0x30
#define CMD_FW_END_ACK       0x31
#define CMD_FW_END_NACK      0x32

#define VECTOR_TABLE_ENTRY_COUNT   48
#define MAX_RETRIES 3
#define FW_SIZE_WAIT_TIMEOUT_MS   30000
#define FW_SIZE_POLL_MS           200

// --- CRC16, sadece chunk seviyesinde kontrol için (Store_Crc32'den ayrı) ---
static uint16_t crc16_ccitt(const uint8_t *data, uint16_t length)
{
    uint16_t crc = 0xFFFF;
    for (uint16_t i = 0; i < length; i++)
    {
        crc ^= (uint16_t)(data[i] << 8);
        for (uint8_t bit = 0; bit < 8; bit++)
        {
            if (crc & 0x8000)
                crc = (crc << 1) ^ 0x1021;
            else
                crc = crc << 1;
        }
    }
    return crc;
}

uint8_t wait_for_handshake(void)
{
    uint32_t start_tick = HAL_GetTick();
    uint8_t rx_byte;

    while ((HAL_GetTick() - start_tick) < HANDSHAKE_TIMEOUT_MS)
    {
        HAL_StatusTypeDef status = HAL_UART_Receive(&huart1, &rx_byte, 1, HANDSHAKE_POLL_MS);

        if (status == HAL_OK && rx_byte == SIG_HANDSHAKE_REQ)
        {
            uint8_t dummy;
            while (HAL_UART_Receive(&huart1, &dummy, 1, FLUSH_TIMEOUT_MS) == HAL_OK) { }

            uint8_t ack = SIG_HANDSHAKE_ACK;
            HAL_UART_Transmit(&huart1, &ack, 1, 100);
            return 1;
        }
    }
    return 0;
}

// --- Firmware boyutu al + Store_Begin ile oturumu başlat ---
static uint8_t receive_fw_size(uint16_t *out_fw_size)
{
    uint8_t cmd_byte;
    uint8_t size_bytes[2];

    uint32_t start_tick = HAL_GetTick();
    uint8_t got_cmd = 0;

    while ((HAL_GetTick() - start_tick) < FW_SIZE_WAIT_TIMEOUT_MS)
    {
        if (HAL_UART_Receive(&huart1, &cmd_byte, 1, FW_SIZE_POLL_MS) == HAL_OK)
        {
            got_cmd = 1;
            break;
        }
    }

    if (!got_cmd || cmd_byte != CMD_FW_SIZE)
        return 0;

    if (HAL_UART_Receive(&huart1, size_bytes, 2, 2000) != HAL_OK)
        return 0;

    uint16_t fw_size = size_bytes[0] | (size_bytes[1] << 8);
    uint8_t response;

    // --- Store_Begin: kapasiteyi kontrol eder, gerekiyorsa NEW->OLD yedekler, NEW'i siler ---
    if (Store_Begin(fw_size))
    {
        response = CMD_FW_SIZE_ACK;
        *out_fw_size = fw_size;
    }
    else
    {
        response = CMD_FW_SIZE_NACK;
    }

    HAL_UART_Transmit(&huart1, &response, 1, 100);
    return (response == CMD_FW_SIZE_ACK) ? 1 : 0;
}

// --- Tek bir chunk al, CRC16 kontrol et, Store_Write ile yaz ---
static uint8_t receive_chunk(uint16_t expected_index)
{
    uint8_t cmd_byte;
    uint8_t chunk_index;
    uint8_t chunk_data[CHUNK_SIZE];
    uint8_t crc_bytes[2];

    if (HAL_UART_Receive(&huart1, &cmd_byte, 1, 1000) != HAL_OK)
        return 0;
    if (cmd_byte != CMD_FW_DATA)
        return 0;
    if (HAL_UART_Receive(&huart1, &chunk_index, 1, 1000) != HAL_OK)
        return 0;
    if (HAL_UART_Receive(&huart1, chunk_data, CHUNK_SIZE, 2000) != HAL_OK)
        return 0;
    if (HAL_UART_Receive(&huart1, crc_bytes, 2, 1000) != HAL_OK)
        return 0;

    uint16_t received_crc = crc_bytes[0] | (crc_bytes[1] << 8);

    if (chunk_index != expected_index)
    {
        uint8_t nack[3] = { CMD_NACK, chunk_index, ERR_SEQUENCE };
        HAL_UART_Transmit(&huart1, nack, 3, 100);
        return 0;
    }

    uint8_t crc_input[1 + CHUNK_SIZE];
    crc_input[0] = chunk_index;
    memcpy(&crc_input[1], chunk_data, CHUNK_SIZE);
    uint16_t calculated_crc = crc16_ccitt(crc_input, 1 + CHUNK_SIZE);

    if (calculated_crc != received_crc)
    {
        uint8_t nack[3] = { CMD_NACK, chunk_index, ERR_CRC_MISMATCH };
        HAL_UART_Transmit(&huart1, nack, 3, 100);
        return 0;
    }

    // --- Store_Write: offset bazlı, flash detaylarıyla biz uğraşmıyoruz ---
    uint32_t offset = (uint32_t)chunk_index * CHUNK_SIZE;

    if (!Store_Write(offset, chunk_data, CHUNK_SIZE))
    {
        uint8_t nack[3] = { CMD_NACK, chunk_index, ERR_FLASH_WRITE_FAIL };
        HAL_UART_Transmit(&huart1, nack, 3, 100);
        return 0;
    }

    uint8_t ack[2] = { CMD_ACK, chunk_index };
    HAL_UART_Transmit(&huart1, ack, 2, 100);
    return 1;
}

// --- Genel CRC32 al, Store_Finish ile oturumu kapat ---
static uint8_t receive_fw_end(uint16_t fw_size)
{
    uint8_t cmd_byte;
    uint8_t crc_bytes[4];

    if (HAL_UART_Receive(&huart1, &cmd_byte, 1, 2000) != HAL_OK)
        return 0;
    if (cmd_byte != CMD_FW_END)
        return 0;
    if (HAL_UART_Receive(&huart1, crc_bytes, 4, 2000) != HAL_OK)
        return 0;

    uint32_t received_crc32 = crc_bytes[0]
                             | (crc_bytes[1] << 8)
                             | (crc_bytes[2] << 16)
                             | ((uint32_t)crc_bytes[3] << 24);

    uint8_t finish_ok = Store_Finish(fw_size, received_crc32);
    uint8_t response = finish_ok ? CMD_FW_END_ACK : CMD_FW_END_NACK;

    if (!finish_ok)
    {
        // --- GEÇİCİ DEBUG: sadece başarısız olunca, kontrollü şekilde 8 byte gönder ---
        uint32_t vectors[2];
        memcpy(vectors, (const void *)APP_NEW_ADDRESS, 8);
        HAL_UART_Transmit(&huart1, (uint8_t *)vectors, 8, 100);
    }

    HAL_UART_Transmit(&huart1, &response, 1, 100);
    return (response == CMD_FW_END_ACK) ? 1 : 0;
}

void run_update_flow(void)
{
    uint16_t fw_size;

    if (!receive_fw_size(&fw_size))
        return;
    uint16_t total_chunks = (fw_size + CHUNK_SIZE - 1) / CHUNK_SIZE;

    for (uint16_t i = 0; i < total_chunks; i++)
    {
        uint8_t chunk_ok = 0;
        for (uint8_t attempt = 0; attempt < MAX_RETRIES; attempt++)
        {
            if (receive_chunk(i))
            {
                chunk_ok = 1;
                break;
            }
        }
        if (!chunk_ok)
        {

            NVIC_SystemReset();
        }
    }
    if (!receive_fw_end(fw_size))
    {

        NVIC_SystemReset();
    }
}


void jump_to_application(void)
{
    uint32_t app_stack_ptr     = *(volatile uint32_t *)(APP_NEW_ADDRESS);
    uint32_t app_reset_handler = *(volatile uint32_t *)(APP_NEW_ADDRESS + 4);

    __disable_irq();
    HAL_UART_DeInit(&huart1);

    volatile uint32_t *vector_table_src = (volatile uint32_t *)APP_NEW_ADDRESS;
    volatile uint32_t *vector_table_dst = (volatile uint32_t *)0x20000000;

    for (uint32_t i = 0; i < VECTOR_TABLE_ENTRY_COUNT; i++)
        vector_table_dst[i] = vector_table_src[i];

    __HAL_RCC_SYSCFG_CLK_ENABLE();
    SYSCFG->CFGR1 &= ~SYSCFG_CFGR1_MEM_MODE;
    SYSCFG->CFGR1 |= (SYSCFG_CFGR1_MEM_MODE_0 | SYSCFG_CFGR1_MEM_MODE_1);

    __asm volatile (
        "msr msp, %0   \n"
        "bx %1         \n"
        :
        : "r" (app_stack_ptr), "r" (app_reset_handler)
        :
    );
}

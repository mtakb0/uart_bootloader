#include "app_logic.h"

#define CMD_RESET_REQUEST      0x50

static void simple_delay(uint32_t count)
{
    for (volatile uint32_t i = 0; i < count; i++)
    {
        __NOP();
    }
}

void app_main_loop(void)
{
    while (1)
    {
        HAL_GPIO_TogglePin(GPIOC, LD3_Pin);
        HAL_GPIO_TogglePin(GPIOC, LD4_Pin);
        simple_delay(2000000);


        if (__HAL_UART_GET_FLAG(&huart1, UART_FLAG_RXNE))
        {
            uint8_t rx_byte = (uint8_t)(huart1.Instance->RDR & 0xFF);

            if (rx_byte == CMD_RESET_REQUEST)
            {
                NVIC_SystemReset();
            }
        }
    }
}

#ifndef BOOTLOADER_H
#define BOOTLOADER_H

#include <stdint.h>
#include "main.h"

extern UART_HandleTypeDef huart1;

uint8_t wait_for_handshake(void);
void run_update_flow(void);
void jump_to_application(void);

#endif

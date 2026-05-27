#ifndef APP_CAN_H
#define APP_CAN_H

#include <stdint.h>
#include "can_config.h"

void AppCan_Init(void);
void AppCan_StartTasks(void);

/* Application gọi hàm này để đưa frame vào tx_queue. */
uint8_t AppCan_SendAsync(const CAN_Message_t *message, uint32_t timeout_ms);

#endif
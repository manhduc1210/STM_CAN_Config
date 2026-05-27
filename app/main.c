#include <stdint.h>

#include "stm32f407xx.h"
#include "can_config.h"
#include "can_app.h"

#include "FreeRTOS.h"
#include "task.h"

#define APP_START_ADDRESS 0x08020000UL

#define CAN_NM_MSG_ID           0x500U
#define CAN_NM_DLC              8U
#define CAN_NM_CYCLE_MS         640U

#define APP_TASK_STACK_SIZE     256U
#define APP_TASK_PRIORITY       2U

static void ApplicationTask(void *argument);
static void BuildNmMessage(CAN_Message_t *message);
void vApplicationStackOverflowHook(TaskHandle_t task, char *task_name);
void vApplicationMallocFailedHook(void);

int main(void)
{
    SCB->VTOR = APP_START_ADDRESS;

    if (CAN_ConfigInit(CAN_BITRATE_500K) != CAN_STATUS_OK)
    {
        while (1)
        {
            /* CAN init failed */
        }
    }
    AppCan_Init();
    AppCan_StartTasks();

    (void)xTaskCreate(ApplicationTask,
                      "app",
                      APP_TASK_STACK_SIZE,
                      0,
                      APP_TASK_PRIORITY,
                      0);

    vTaskStartScheduler();

    while (1)
    {
        /* Should not reach here unless scheduler start failed. */
    }
}

static void ApplicationTask(void *argument)
{
    TickType_t last_wake_time;
    CAN_Message_t nm_message;

    (void)argument;

    last_wake_time = xTaskGetTickCount();

    while (1)
    {
        BuildNmMessage(&nm_message);

        /*
         * Push NM frame to tx_queue.
         * CAN_TxTask will wait mailbox and send it.
         */
        (void)AppCan_SendAsync(&nm_message, 0U);

        vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(CAN_NM_CYCLE_MS));
    }
}

static void BuildNmMessage(CAN_Message_t *message)
{
    if (message == 0)
    {
        return;
    }

    message->msg_id = CAN_NM_MSG_ID;
    message->dlc = CAN_NM_DLC;
    message->is_remote_frame = 0U;

    for (uint8_t i = 0U; i < CAN_NM_DLC; i++)
    {
        message->data[i] = 0U;
    }

    /*
     * TODO: pack NM payload theo spec thật.
     *
     * Ví dụ generic AUTOSAR-like NM:
     *   data[0] = Control Bit Vector
     *   data[1] = Source Node Identifier
     *   data[2..7] = User data
     */
    message->data[0] = 0x00U;
    message->data[1] = 0x01U;
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *task_name)
{
    (void)task;
    (void)task_name;

    taskDISABLE_INTERRUPTS();
    while (1)
    {
    }
}

void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();
    while (1)
    {
    }
}

#include "can_app.h"

#include "stm32f407xx.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

#define CAN_RX_QUEUE_LENGTH     16U
#define CAN_TX_QUEUE_LENGTH     16U
#define CAN_RX_TASK_STACK       256U
#define CAN_TX_TASK_STACK       256U
#define CAN_RX_TASK_PRIORITY    3U
#define CAN_TX_TASK_PRIORITY    3U

static QueueHandle_t s_can_rx_queue;
static QueueHandle_t s_can_tx_queue;

static volatile uint32_t s_can_rx_drop_count;
static volatile uint32_t s_can_tx_busy_count;

static void AppCan_RxTask(void *argument);
static void AppCan_TxTask(void *argument);
static void AppCan_ParseRxMessage(const CAN_Message_t *message);
static CAN_Status_t AppCan_LoadTxMailbox(const CAN_Message_t *message);

void AppCan_Init(void)
{
    s_can_rx_queue = xQueueCreate(CAN_RX_QUEUE_LENGTH, sizeof(CAN_Message_t));
    s_can_tx_queue = xQueueCreate(CAN_TX_QUEUE_LENGTH, sizeof(CAN_Message_t));

    /*
     * FreeRTOS rule:
     * CAN1_RX0_IRQn priority must be numerically >=
     * configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY if ISR calls xQueueSendFromISR().
     */
    NVIC_SetPriority(CAN1_RX0_IRQn, 5U);

    CAN_EnableRxInterrupt();
}

void AppCan_StartTasks(void)
{
    (void)xTaskCreate(AppCan_RxTask,
                      "can_rx",
                      CAN_RX_TASK_STACK,
                      0,
                      CAN_RX_TASK_PRIORITY,
                      0);

    (void)xTaskCreate(AppCan_TxTask,
                      "can_tx",
                      CAN_TX_TASK_STACK,
                      0,
                      CAN_TX_TASK_PRIORITY,
                      0);
}

uint8_t AppCan_SendAsync(const CAN_Message_t *message, uint32_t timeout_ms)
{
    if ((message == 0) || (s_can_tx_queue == 0))
    {
        return 0U;
    }

    return (xQueueSend(s_can_tx_queue,
                       message,
                       pdMS_TO_TICKS(timeout_ms)) == pdPASS) ? 1U : 0U;
}

/*
 * ISR flow:
 *   CAN RX interrupt
 *   -> read FIFO0 mailbox registers
 *   -> release FIFO0
 *   -> push copied frame to rx_queue
 *   -> return ISR
 */
void CAN1_RX0_IRQHandler(void)
{
    BaseType_t higher_priority_task_woken = pdFALSE;

    while ((CAN1->RF0R & CAN_RF0R_FMP0) != 0U)
    {
        CAN_Message_t message;
        uint32_t rir = CAN1->sFIFOMailBox[0].RIR;
        uint32_t rdtr = CAN1->sFIFOMailBox[0].RDTR;
        uint32_t rdlr = CAN1->sFIFOMailBox[0].RDLR;
        uint32_t rdhr = CAN1->sFIFOMailBox[0].RDHR;

        message.msg_id = (uint16_t)((rir & CAN_RI0R_STID) >> CAN_RI0R_STID_Pos);
        message.dlc = (uint8_t)(rdtr & CAN_RDT0R_DLC);
        if (message.dlc > CAN_DATA_MAX_LENGTH)
        {
            message.dlc = CAN_DATA_MAX_LENGTH;
        }

        message.is_remote_frame = ((rir & CAN_RI0R_RTR) != 0U) ? 1U : 0U;

        message.data[0] = (uint8_t)(rdlr >> 0U);
        message.data[1] = (uint8_t)(rdlr >> 8U);
        message.data[2] = (uint8_t)(rdlr >> 16U);
        message.data[3] = (uint8_t)(rdlr >> 24U);
        message.data[4] = (uint8_t)(rdhr >> 0U);
        message.data[5] = (uint8_t)(rdhr >> 8U);
        message.data[6] = (uint8_t)(rdhr >> 16U);
        message.data[7] = (uint8_t)(rdhr >> 24U);

        /* Release FIFO as early as possible after copying registers. */
        CAN1->RF0R |= CAN_RF0R_RFOM0;

        if (s_can_rx_queue != 0)
        {
            if (xQueueSendFromISR(s_can_rx_queue,
                                  &message,
                                  &higher_priority_task_woken) != pdPASS)
            {
                s_can_rx_drop_count++;
            }
        }
    }

    portYIELD_FROM_ISR(higher_priority_task_woken);
}

static void AppCan_RxTask(void *argument)
{
    CAN_Message_t rx_message;

    (void)argument;

    while (1)
    {
        if (xQueueReceive(s_can_rx_queue, &rx_message, portMAX_DELAY) == pdPASS)
        {
            AppCan_ParseRxMessage(&rx_message);
        }
    }
}

static void AppCan_ParseRxMessage(const CAN_Message_t *message)
{
    if (message == 0)
    {
        return;
    }

    switch (message->msg_id)
    {
        case 0x108U:
        {
            uint8_t alive = CAN_MessageGetAliveCounter(message);
            uint8_t crc_ok = CAN_MessageIsCrcValid(message);

            if (crc_ok != 0U)
            {
                /*
                 * Parse command / update state / notify app here.
                 * alive contains Rolling_Counter_0x108.
                 */
                (void)alive;
            }
            break;
        }

        default:
            break;
    }
}

static void AppCan_TxTask(void *argument)
{
    CAN_Message_t tx_message;

    (void)argument;

    while (1)
    {
        if (xQueueReceive(s_can_tx_queue, &tx_message, portMAX_DELAY) == pdPASS)
        {
            while (AppCan_LoadTxMailbox(&tx_message) == CAN_STATUS_BUSY)
            {
                s_can_tx_busy_count++;
                vTaskDelay(pdMS_TO_TICKS(1U));
            }
        }
    }
}

static CAN_Status_t AppCan_LoadTxMailbox(const CAN_Message_t *message)
{
    uint32_t mailbox;
    uint32_t tdlr = 0U;
    uint32_t tdhr = 0U;

    if ((message == 0) ||
        (message->msg_id > CAN_STD_ID_MAX) ||
        (message->dlc > CAN_DATA_MAX_LENGTH))
    {
        return CAN_STATUS_INVALID_PARAM;
    }

    if ((CAN1->TSR & CAN_TSR_TME) == 0U)
    {
        return CAN_STATUS_BUSY;
    }

    if ((CAN1->TSR & CAN_TSR_TME0) != 0U)
    {
        mailbox = 0U;
    }
    else if ((CAN1->TSR & CAN_TSR_TME1) != 0U)
    {
        mailbox = 1U;
    }
    else
    {
        mailbox = 2U;
    }

    for (uint8_t i = 0U; i < message->dlc; i++)
    {
        if (i < 4U)
        {
            tdlr |= ((uint32_t)message->data[i] << (8U * i));
        }
        else
        {
            tdhr |= ((uint32_t)message->data[i] << (8U * (i - 4U)));
        }
    }

    CAN1->sTxMailBox[mailbox].TIR = ((uint32_t)message->msg_id << CAN_TI0R_STID_Pos);
    CAN1->sTxMailBox[mailbox].TDTR = (uint32_t)(message->dlc & 0x0FU);
    CAN1->sTxMailBox[mailbox].TDLR = tdlr;
    CAN1->sTxMailBox[mailbox].TDHR = tdhr;

    CAN1->sTxMailBox[mailbox].TIR |= CAN_TI0R_TXRQ;

    return CAN_STATUS_OK;
}

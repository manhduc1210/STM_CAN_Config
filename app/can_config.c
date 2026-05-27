#include "can_config.h"

#include "stm32f407xx.h"

#define CAN_INIT_TIMEOUT       1000000UL
#define CAN1_RX_PIN            8U
#define CAN1_TX_PIN            9U
#define CAN_GPIO_AF9           9U
#define CAN_FILTER_BANK0       0U

static void can_gpio_init(void);
static uint32_t can_bitrate_to_btr(CAN_Bitrate_t bitrate);
static CAN_Status_t can_enter_init_mode(void);
static CAN_Status_t can_leave_init_mode(void);

CAN_Status_t CAN_ConfigInit(CAN_Bitrate_t bitrate)
{
    uint32_t btr = can_bitrate_to_btr(bitrate);

    if (btr == 0U)
    {
        return CAN_STATUS_INVALID_PARAM;
    }

    can_gpio_init();

    /* Enable CAN1 peripheral clock on APB1. */
    RCC->APB1ENR |= RCC_APB1ENR_CAN1EN;
    (void)RCC->APB1ENR;

    /* Reset bxCAN before applying timing/filter configuration. */
    CAN1->MCR |= CAN_MCR_RESET;
    while ((CAN1->MCR & CAN_MCR_RESET) != 0U)
    {
        /* Hardware clears RESET when the peripheral is ready. */
    }

    if (can_enter_init_mode() != CAN_STATUS_OK)
    {
        return CAN_STATUS_TIMEOUT;
    }

    /*
     * ABOM: auto recover from bus-off.
     * AWUM: wake automatically when bus activity appears.
     * TXFP: transmit mailboxes use request order priority.
     */
    CAN1->MCR = CAN_MCR_INRQ | CAN_MCR_ABOM | CAN_MCR_AWUM | CAN_MCR_TXFP;

    /* Normal mode: SILM=0, LBKM=0. Timing fields are encoded as value - 1. */
    CAN1->BTR = btr;

    CAN_ConfigAcceptAllStd();

    return can_leave_init_mode();
}

void CAN_ConfigAcceptAllStd(void)
{
    uint32_t bank_bit = (1UL << CAN_FILTER_BANK0);

    CAN1->FMR |= CAN_FMR_FINIT;

    CAN1->FA1R &= ~bank_bit;    /* Disable filter while editing. */
    CAN1->FM1R &= ~bank_bit;    /* Identifier mask mode. */
    CAN1->FS1R |= bank_bit;     /* 32-bit filter scale. */
    CAN1->FFA1R &= ~bank_bit;   /* Assign to FIFO0. */

    /*
     * FR1 = expected identifier bits.
     * FR2 = mask bits. Mask only IDE, so FIFO0 accepts all standard frames
     * and rejects extended frames.
     */
    CAN1->sFilterRegister[CAN_FILTER_BANK0].FR1 = 0U;
    CAN1->sFilterRegister[CAN_FILTER_BANK0].FR2 = CAN_TI0R_IDE;

    CAN1->FA1R |= bank_bit;
    CAN1->FMR &= ~CAN_FMR_FINIT;
}

CAN_Status_t CAN_ConfigFilterStdId(uint16_t msg_id, uint16_t msg_mask)
{
    uint32_t bank_bit = (1UL << CAN_FILTER_BANK0);

    if ((msg_id > CAN_STD_ID_MAX) || (msg_mask > CAN_STD_ID_MAX))
    {
        return CAN_STATUS_INVALID_PARAM;
    }

    CAN1->FMR |= CAN_FMR_FINIT;

    CAN1->FA1R &= ~bank_bit;
    CAN1->FM1R &= ~bank_bit;
    CAN1->FS1R |= bank_bit;
    CAN1->FFA1R &= ~bank_bit;

    /*
     * Standard ID sits at bits [31:21] in bxCAN filter registers.
     * Add IDE to the mask so only standard identifiers match.
     */
    CAN1->sFilterRegister[CAN_FILTER_BANK0].FR1 =
        ((uint32_t)(msg_id & CAN_STD_ID_MAX) << CAN_TI0R_STID_Pos);
    CAN1->sFilterRegister[CAN_FILTER_BANK0].FR2 =
        ((uint32_t)(msg_mask & CAN_STD_ID_MAX) << CAN_TI0R_STID_Pos) |
        CAN_TI0R_IDE;

    CAN1->FA1R |= bank_bit;
    CAN1->FMR &= ~CAN_FMR_FINIT;

    return CAN_STATUS_OK;
}

CAN_Status_t CAN_Write(uint16_t msg_id,
                       const uint8_t *data,
                       uint8_t length,
                       uint32_t timeout)
{
    uint32_t mailbox;
    uint32_t tdlr = 0U;
    uint32_t tdhr = 0U;

    if ((msg_id > CAN_STD_ID_MAX) ||
        (length > CAN_DATA_MAX_LENGTH) ||
        ((length > 0U) && (data == 0)))
    {
        return CAN_STATUS_INVALID_PARAM;
    }

    while ((CAN1->TSR & CAN_TSR_TME) == 0U)
    {
        if (timeout == 0U)
        {
            return CAN_STATUS_TIMEOUT;
        }
        timeout--;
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

    for (uint8_t i = 0U; i < length; i++)
    {
        if (i < 4U)
        {
            tdlr |= ((uint32_t)data[i] << (8U * i));
        }
        else
        {
            tdhr |= ((uint32_t)data[i] << (8U * (i - 4U)));
        }
    }

    CAN1->sTxMailBox[mailbox].TIR = ((uint32_t)msg_id << CAN_TI0R_STID_Pos);
    CAN1->sTxMailBox[mailbox].TDTR = (uint32_t)(length & 0x0FU);
    CAN1->sTxMailBox[mailbox].TDLR = tdlr;
    CAN1->sTxMailBox[mailbox].TDHR = tdhr;

    /* Set TXRQ last; hardware starts transmitting after this bit is set. */
    CAN1->sTxMailBox[mailbox].TIR |= CAN_TI0R_TXRQ;

    return CAN_STATUS_OK;
}

CAN_Status_t CAN_Read(CAN_Message_t *message)
{
    uint32_t rir;
    uint32_t rdtr;
    uint32_t rdlr;
    uint32_t rdhr;

    if (message == 0)
    {
        return CAN_STATUS_INVALID_PARAM;
    }

    if ((CAN1->RF0R & CAN_RF0R_FMP0) == 0U)
    {
        return CAN_STATUS_EMPTY;
    }

    rir = CAN1->sFIFOMailBox[0].RIR;
    rdtr = CAN1->sFIFOMailBox[0].RDTR;
    rdlr = CAN1->sFIFOMailBox[0].RDLR;
    rdhr = CAN1->sFIFOMailBox[0].RDHR;

    message->msg_id = (uint16_t)((rir & CAN_RI0R_STID) >> CAN_RI0R_STID_Pos);
    message->dlc = (uint8_t)(rdtr & CAN_RDT0R_DLC);
    if (message->dlc > CAN_DATA_MAX_LENGTH)
    {
        message->dlc = CAN_DATA_MAX_LENGTH;
    }
    message->is_remote_frame = ((rir & CAN_RI0R_RTR) != 0U) ? 1U : 0U;

    message->data[0] = (uint8_t)(rdlr >> 0U);
    message->data[1] = (uint8_t)(rdlr >> 8U);
    message->data[2] = (uint8_t)(rdlr >> 16U);
    message->data[3] = (uint8_t)(rdlr >> 24U);
    message->data[4] = (uint8_t)(rdhr >> 0U);
    message->data[5] = (uint8_t)(rdhr >> 8U);
    message->data[6] = (uint8_t)(rdhr >> 16U);
    message->data[7] = (uint8_t)(rdhr >> 24U);

    /* Release FIFO0 output mailbox so hardware can expose the next frame. */
    CAN1->RF0R |= CAN_RF0R_RFOM0;

    return CAN_STATUS_OK;
}

uint8_t CAN_Available(void)
{
    return (uint8_t)(CAN1->RF0R & CAN_RF0R_FMP0);
}

uint8_t CAN_Crc8Calculate(const uint8_t *data, uint8_t length)
{
    uint8_t crc = CAN_CRC8_INIT;

    if ((data == 0) && (length > 0U))
    {
        return 0U;
    }

    for (uint8_t byte_index = 0U; byte_index < length; byte_index++)
    {
        crc ^= data[byte_index];

        for (uint8_t bit_index = 0U; bit_index < 8U; bit_index++)
        {
            if ((crc & 0x80U) != 0U)
            {
                crc = (uint8_t)((crc << 1U) ^ CAN_CRC8_POLY);
            }
            else
            {
                crc = (uint8_t)(crc << 1U);
            }
        }
    }

    return (uint8_t)(crc ^ CAN_CRC8_XOROUT);
}

CAN_Status_t CAN_MessageSetAliveCounter(CAN_Message_t *message, uint8_t alive_counter)
{
    if ((message == 0) || (message->dlc <= CAN_MSG_ALIVE_BYTE_INDEX))
    {
        return CAN_STATUS_INVALID_PARAM;
    }

    /*
     * Alive counter uses only lower 4 bits of byte 1.
     * Upper 4 bits are kept because another signal may be packed there.
     */
    message->data[CAN_MSG_ALIVE_BYTE_INDEX] =
        (uint8_t)((message->data[CAN_MSG_ALIVE_BYTE_INDEX] & ~CAN_MSG_ALIVE_MASK) |
                  ((alive_counter << CAN_MSG_ALIVE_SHIFT) & CAN_MSG_ALIVE_MASK));

    return CAN_STATUS_OK;
}

uint8_t CAN_MessageGetAliveCounter(const CAN_Message_t *message)
{
    if ((message == 0) || (message->dlc <= CAN_MSG_ALIVE_BYTE_INDEX))
    {
        return 0U;
    }

    return (uint8_t)((message->data[CAN_MSG_ALIVE_BYTE_INDEX] & CAN_MSG_ALIVE_MASK) >>
                     CAN_MSG_ALIVE_SHIFT);
}

CAN_Status_t CAN_MessageUpdateCrc(CAN_Message_t *message)
{
    if ((message == 0) || (message->dlc <= CAN_MSG_CRC_BYTE_INDEX))
    {
        return CAN_STATUS_INVALID_PARAM;
    }

    /*
     * Checksum byte itself is excluded from CRC calculation.
     * For an 8-byte frame this covers data[1]..data[7].
     */
    message->data[CAN_MSG_CRC_BYTE_INDEX] =
        CAN_Crc8Calculate(&message->data[1], (uint8_t)(message->dlc - 1U));

    return CAN_STATUS_OK;
}

uint8_t CAN_MessageIsCrcValid(const CAN_Message_t *message)
{
    uint8_t expected_crc;

    if ((message == 0) || (message->dlc <= CAN_MSG_CRC_BYTE_INDEX))
    {
        return 0U;
    }

    expected_crc = CAN_Crc8Calculate(&message->data[1], (uint8_t)(message->dlc - 1U));

    return (message->data[CAN_MSG_CRC_BYTE_INDEX] == expected_crc) ? 1U : 0U;
}

CAN_Status_t CAN_MessageProtect(CAN_Message_t *message, uint8_t alive_counter)
{
    CAN_Status_t status;

    status = CAN_MessageSetAliveCounter(message, alive_counter);
    if (status != CAN_STATUS_OK)
    {
        return status;
    }

    return CAN_MessageUpdateCrc(message);
}

void CAN_EnableRxInterrupt(void)
{
    CAN1->IER |= CAN_IER_FMPIE0;
    NVIC_EnableIRQ(CAN1_RX0_IRQn);
}

void CAN_DisableRxInterrupt(void)
{
    NVIC_DisableIRQ(CAN1_RX0_IRQn);
    CAN1->IER &= ~CAN_IER_FMPIE0;
}

__attribute__((weak)) void CAN_RxCallback(const CAN_Message_t *message)
{
    (void)message;
}

__attribute__((weak)) void CAN1_RX0_IRQHandler(void)
{
    CAN_Message_t message;

    while (CAN_Read(&message) == CAN_STATUS_OK)
    {
        CAN_RxCallback(&message);
    }
}

static void can_gpio_init(void)
{
    /* Enable GPIOB clock for PB8/PB9. */
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN;
    (void)RCC->AHB1ENR;

    /* Alternate function mode on PB8 and PB9. */
    GPIOB->MODER &= ~((3UL << (CAN1_RX_PIN * 2U)) |
                      (3UL << (CAN1_TX_PIN * 2U)));
    GPIOB->MODER |= ((2UL << (CAN1_RX_PIN * 2U)) |
                     (2UL << (CAN1_TX_PIN * 2U)));

    /* Push-pull, high speed, no internal pull. Use an external CAN transceiver. */
    GPIOB->OTYPER &= ~((1UL << CAN1_RX_PIN) | (1UL << CAN1_TX_PIN));
    GPIOB->OSPEEDR |= ((3UL << (CAN1_RX_PIN * 2U)) |
                       (3UL << (CAN1_TX_PIN * 2U)));
    GPIOB->PUPDR &= ~((3UL << (CAN1_RX_PIN * 2U)) |
                      (3UL << (CAN1_TX_PIN * 2U)));

    GPIOB->AFR[1] &= ~((0xFUL << ((CAN1_RX_PIN - 8U) * 4U)) |
                       (0xFUL << ((CAN1_TX_PIN - 8U) * 4U)));
    GPIOB->AFR[1] |= ((CAN_GPIO_AF9 << ((CAN1_RX_PIN - 8U) * 4U)) |
                      (CAN_GPIO_AF9 << ((CAN1_TX_PIN - 8U) * 4U)));
}

static uint32_t can_bitrate_to_btr(CAN_Bitrate_t bitrate)
{
    uint32_t brp;

    /*
     * PCLK1 = 16 MHz, 16 time quanta per bit:
     *   bitrate = PCLK1 / (BRP * 16)
     * Sample point = (1 Sync + 13 TS1) / 16 = 87.5%.
     */
    switch (bitrate)
    {
        case CAN_BITRATE_125K:
            brp = 8U;
            break;
        case CAN_BITRATE_250K:
            brp = 4U;
            break;
        case CAN_BITRATE_500K:
            brp = 2U;
            break;
        case CAN_BITRATE_1M:
            brp = 1U;
            break;
        default:
            return 0U;
    }

    return ((brp - 1U) << CAN_BTR_BRP_Pos) |
           ((13U - 1U) << CAN_BTR_TS1_Pos) |
           ((2U - 1U) << CAN_BTR_TS2_Pos) |
           ((1U - 1U) << CAN_BTR_SJW_Pos);
}

static CAN_Status_t can_enter_init_mode(void)
{
    uint32_t timeout = CAN_INIT_TIMEOUT;

    CAN1->MCR |= CAN_MCR_INRQ;
    CAN1->MCR &= ~CAN_MCR_SLEEP;

    while ((CAN1->MSR & CAN_MSR_INAK) == 0U)
    {
        if (timeout == 0U)
        {
            return CAN_STATUS_TIMEOUT;
        }
        timeout--;
    }

    return CAN_STATUS_OK;
}

static CAN_Status_t can_leave_init_mode(void)
{
    uint32_t timeout = CAN_INIT_TIMEOUT;

    CAN1->MCR &= ~CAN_MCR_INRQ;

    while ((CAN1->MSR & CAN_MSR_INAK) != 0U)
    {
        if (timeout == 0U)
        {
            return CAN_STATUS_TIMEOUT;
        }
        timeout--;
    }

    return CAN_STATUS_OK;
}

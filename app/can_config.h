#ifndef CAN_CONFIG_H
#define CAN_CONFIG_H

#include <stdint.h>

/*
 * Bare-metal CAN1 driver for STM32F407VG.
 *
 * Default pins:
 *   PB8  -> CAN1_RX, AF9
 *   PB9  -> CAN1_TX, AF9
 *
 * This module is for standard 11-bit CAN identifiers.
 */

#define CAN_STD_ID_MAX       0x7FFU
#define CAN_DATA_MAX_LENGTH  8U

/*
 * Common protected-message layout from the DBC:
 *   data[0]        = CRC8/checksum
 *   data[1] bit0-3 = alive/rolling counter
 *
 * DBC example:
 *   Checksum_0x108        : 7|8@0+
 *   Rolling_Counter_0x108 : 11|4@0+
 */
#define CAN_MSG_CRC_BYTE_INDEX    0U
#define CAN_MSG_ALIVE_BYTE_INDEX  1U
#define CAN_MSG_ALIVE_MASK        0x0FU
#define CAN_MSG_ALIVE_SHIFT       0U

/* Default CRC8 profile: CRC-8/SAE-J1850 style, common in automotive CAN. */
#define CAN_CRC8_POLY             0x1DU
#define CAN_CRC8_INIT             0xFFU
#define CAN_CRC8_XOROUT           0xFFU

typedef enum
{
    CAN_STATUS_OK = 0,
    CAN_STATUS_ERROR,
    CAN_STATUS_TIMEOUT,
    CAN_STATUS_EMPTY,
    CAN_STATUS_BUSY,
    CAN_STATUS_INVALID_PARAM
} CAN_Status_t;

typedef enum
{
    CAN_BITRATE_125K = 0,
    CAN_BITRATE_250K,
    CAN_BITRATE_500K,
    CAN_BITRATE_1M
} CAN_Bitrate_t;

typedef struct
{
    uint16_t msg_id;                    /* Standard 11-bit message ID: 0x000..0x7FF */
    uint8_t dlc;                        /* Data length: 0..8 */
    uint8_t data[CAN_DATA_MAX_LENGTH];  /* Payload bytes */
    uint8_t is_remote_frame;            /* 0 = data frame, 1 = remote frame */
} CAN_Message_t;

/*
 * Init CAN1 in normal mode and configure a default filter that receives all
 * standard CAN frames into FIFO0.
 *
 * Note: bit timing values assume PCLK1 = 16 MHz, which matches this project
 * when running from the reset/default clock tree. If APB1 clock is changed,
 * update can_bitrate_to_btr() in can_config.c.
 */
CAN_Status_t CAN_ConfigInit(CAN_Bitrate_t bitrate);

/* Change filter bank 0 to accept every standard 11-bit frame. */
void CAN_ConfigAcceptAllStd(void);

/*
 * Change filter bank 0 to receive only standard IDs matching:
 *   (rx_id & msg_mask) == (msg_id & msg_mask)
 *
 * Examples:
 *   CAN_ConfigFilterStdId(0x123, 0x7FF) receives only ID 0x123.
 *   CAN_ConfigFilterStdId(0x120, 0x7F0) receives 0x120..0x12F.
 */
CAN_Status_t CAN_ConfigFilterStdId(uint16_t msg_id, uint16_t msg_mask);

/* Queue one standard data frame for transmit. timeout is a loop counter. */
CAN_Status_t CAN_Write(uint16_t msg_id,
                       const uint8_t *data,
                       uint8_t length,
                       uint32_t timeout);

/* Read one frame from FIFO0 using polling. Returns CAN_STATUS_EMPTY if no data. */
CAN_Status_t CAN_Read(CAN_Message_t *message);

/* Number of pending frames in FIFO0: 0..3. */
uint8_t CAN_Available(void);

/*
 * CRC/alive helpers for messages where:
 *   byte 0 = CRC8
 *   byte 1 lower nibble = alive counter
 *
 * CRC is calculated over data[1]..data[dlc-1], so byte 0 is excluded.
 */
uint8_t CAN_Crc8Calculate(const uint8_t *data, uint8_t length);

CAN_Status_t CAN_MessageSetAliveCounter(CAN_Message_t *message, uint8_t alive_counter);
uint8_t CAN_MessageGetAliveCounter(const CAN_Message_t *message);

CAN_Status_t CAN_MessageUpdateCrc(CAN_Message_t *message);
uint8_t CAN_MessageIsCrcValid(const CAN_Message_t *message);

CAN_Status_t CAN_MessageProtect(CAN_Message_t *message, uint8_t alive_counter);

/* Enable/disable RX FIFO0 interrupt. Handler calls CAN_RxCallback(). */
void CAN_EnableRxInterrupt(void);
void CAN_DisableRxInterrupt(void);

/*
 * Optional callback for interrupt mode.
 * Define this function in another .c file to handle incoming frames.
 */
void CAN_RxCallback(const CAN_Message_t *message);

#endif /* CAN_CONFIG_H */

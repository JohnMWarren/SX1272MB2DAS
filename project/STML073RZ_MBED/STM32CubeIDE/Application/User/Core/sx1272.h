#ifndef SX1272_H
#define SX1272_H

#include "main.h"
#include <stdint.h>

/* Значення за замовчуванням (діють після старту, потім змінюються командою з ПК) */
#define LORA_FREQ_HZ     868100000UL
#define LORA_TX_POWER    14      /* дБм, RFO: -1..14 */
#define LORA_SF          7       /* 7..12 */
#define LORA_BW_BITS     0       /* 0=125кГц, 1=250кГц, 2=500кГц */
#define LORA_CR_BITS     1       /* 1=4/5 .. 4=4/8 */

typedef struct {
    uint32_t freq_hz;   /* 860 000 000 .. 1 020 000 000 */
    uint8_t  bw;        /* 0..2 */
    uint8_t  sf;        /* 7..12 */
    uint8_t  cr;        /* 1..4 */
    int8_t   pwr;       /* -1..14 dBm (RFO) */
    uint16_t pre;       /* 6..65535 */
    uint8_t  sync;      /* 0..255 */
    uint8_t  crc;       /* 0/1 */
} sx1272_cfg_t;

/* Повертає RegVersion. 0x22 = SX1272 знайдено і налаштовано значеннями за замовчуванням */
uint8_t SX1272_Init(SPI_HandleTypeDef *hspi);

/* Застосувати налаштування (0=ok, -1=параметри поза межами). Після цього радіо в режимі RX */
int     SX1272_SetConfig(const sx1272_cfg_t *c);
/* Прочитати реальні налаштування з регістрів чіпа */
void    SX1272_GetConfig(sx1272_cfg_t *c);

void    SX1272_StartRx(void);
int     SX1272_Send(const uint8_t *data, uint8_t len);      /* 0=ok, -1=таймаут */
int     SX1272_Receive(uint8_t *buf, uint8_t maxlen);       /* >0 довжина, 0 нічого, -1 CRC-помилка */

int16_t SX1272_LastRssi(void);   /* дБм останнього прийнятого пакета */
int8_t  SX1272_LastSnr(void);    /* дБ */

uint8_t SX1272_Read(uint8_t reg);
void    SX1272_Write(uint8_t reg, uint8_t val);

int SX1272_ConfigString(char *buf, uint16_t size);

#endif

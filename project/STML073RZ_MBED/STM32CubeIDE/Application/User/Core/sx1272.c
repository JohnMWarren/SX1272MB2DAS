#include "sx1272.h"

#define REG_FIFO              0x00
#define REG_OPMODE            0x01
#define REG_FRF_MSB           0x06
#define REG_PA_CONFIG         0x09
#define REG_FIFO_ADDR_PTR     0x0D
#define REG_FIFO_TX_BASE      0x0E
#define REG_FIFO_RX_BASE      0x0F
#define REG_FIFO_RX_CURRENT   0x10
#define REG_IRQ_FLAGS         0x12
#define REG_RX_NB_BYTES       0x13
#define REG_PKT_SNR           0x19
#define REG_PKT_RSSI          0x1A
#define REG_MODEM_CONFIG1     0x1D
#define REG_MODEM_CONFIG2     0x1E
#define REG_PREAMBLE_MSB      0x20
#define REG_PREAMBLE_LSB      0x21
#define REG_PAYLOAD_LENGTH    0x22
#define REG_MAX_PAYLOAD       0x23
#define REG_SYNC_WORD         0x39
#define REG_VERSION           0x42

#define MODE_LORA             0x80
#define MODE_SLEEP            0x00
#define MODE_STDBY            0x01
#define MODE_TX               0x03
#define MODE_RX_CONT          0x05

#define IRQ_RX_DONE           0x40
#define IRQ_CRC_ERR           0x20
#define IRQ_TX_DONE           0x08

#define RSSI_OFFSET           (-139)

static SPI_HandleTypeDef *hs;
static const uint32_t bw_hz[3] = { 125000, 250000, 500000 };
static int16_t last_rssi;
static int8_t  last_snr;

#include <stdio.h>

int SX1272_ConfigString(char *buf, uint16_t size)
{
    sx1272_cfg_t c;
    SX1272_GetConfig(&c);

    return snprintf(buf, size,
        "FREQ=%lu BW=%u SF=%u CR=4/%u PWR=%d PRE=%u SYNC=0x%02X CRC=%u\r\n",
        (unsigned long)c.freq_hz,
        c.bw,
        c.sf,
        c.cr + 4,
        c.pwr,
        c.pre,
        c.sync,
        c.crc);
}


static inline void nss(uint8_t level)
{
    HAL_GPIO_WritePin(RADIO_NSS_GPIO_Port, RADIO_NSS_Pin, level ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static inline void antsw(uint8_t tx)
{
    HAL_GPIO_WritePin(RADIO_ANT_SW_GPIO_Port, RADIO_ANT_SW_Pin, tx ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

void SX1272_Write(uint8_t reg, uint8_t val)
{
    uint8_t tx[2] = { (uint8_t)(reg | 0x80), val };
    nss(0);
    HAL_SPI_Transmit(hs, tx, 2, 10);
    nss(1);
}

uint8_t SX1272_Read(uint8_t reg)
{
    uint8_t tx[2] = { (uint8_t)(reg & 0x7F), 0x00 };
    uint8_t rx[2] = { 0, 0 };
    nss(0);
    HAL_SPI_TransmitReceive(hs, tx, rx, 2, 10);
    nss(1);
    return rx[1];
}

static void write_fifo(const uint8_t *buf, uint8_t len)
{
    uint8_t a = REG_FIFO | 0x80;
    nss(0);
    HAL_SPI_Transmit(hs, &a, 1, 10);
    HAL_SPI_Transmit(hs, (uint8_t *)buf, len, 100);
    nss(1);
}

static void read_fifo(uint8_t *buf, uint8_t len)
{
    uint8_t a = REG_FIFO & 0x7F;
    nss(0);
    HAL_SPI_Transmit(hs, &a, 1, 10);
    HAL_SPI_Receive(hs, buf, len, 100);
    nss(1);
}

/* У SX1272 RESET активний рівнем HIGH: 1 мс High, потім Hi-Z, пауза 6 мс */
static void radio_reset(void)
{
    GPIO_InitTypeDef g = {0};
    g.Pin   = RADIO_RESET_Pin;
    g.Mode  = GPIO_MODE_OUTPUT_PP;
    g.Pull  = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(RADIO_RESET_GPIO_Port, &g);
    HAL_GPIO_WritePin(RADIO_RESET_GPIO_Port, RADIO_RESET_Pin, GPIO_PIN_SET);
    HAL_Delay(1);
    g.Mode = GPIO_MODE_INPUT;
    HAL_GPIO_Init(RADIO_RESET_GPIO_Port, &g);
    HAL_Delay(6);
}

int SX1272_SetConfig(const sx1272_cfg_t *c)
{
    if (c->freq_hz < 860000000UL || c->freq_hz > 1020000000UL) return -1;
    if (c->bw > 2 || c->sf < 7 || c->sf > 12 || c->cr < 1 || c->cr > 4) return -1;
    if (c->pwr < -1 || c->pwr > 14 || c->pre < 6) return -1;

    SX1272_Write(REG_OPMODE, MODE_LORA | MODE_STDBY);

    /* Frf = F * 2^19 / 32 МГц */
    uint32_t frf = (uint32_t)(((uint64_t)c->freq_hz << 19) / 32000000ULL);
    SX1272_Write(REG_FRF_MSB,     (frf >> 16) & 0xFF);
    SX1272_Write(REG_FRF_MSB + 1, (frf >> 8)  & 0xFF);
    SX1272_Write(REG_FRF_MSB + 2,  frf        & 0xFF);

    /* PA: RFO (PaSelect=0), Pout = -1 + OutputPower */
    SX1272_Write(REG_PA_CONFIG, (uint8_t)((c->pwr + 1) & 0x0F));

    /* LowDataRateOptimize, коли тривалість символу 2^SF/BW > 16 мс */
    uint8_t ldro = (((1UL << c->sf) * 1000UL) > 16UL * bw_hz[c->bw]) ? 1 : 0;

    /* ModemConfig1: BW[7:6] CR[5:3] ImplicitHdr[2]=0 RxCrcOn[1] LDRO[0] */
    SX1272_Write(REG_MODEM_CONFIG1,
                 (uint8_t)((c->bw << 6) | (c->cr << 3) | ((c->crc ? 1 : 0) << 1) | ldro));
    /* ModemConfig2: SF[7:4] AgcAutoOn[2]=1 */
    SX1272_Write(REG_MODEM_CONFIG2, (uint8_t)((c->sf << 4) | (1 << 2)));

    SX1272_Write(REG_PREAMBLE_MSB, (uint8_t)(c->pre >> 8));
    SX1272_Write(REG_PREAMBLE_LSB, (uint8_t)(c->pre & 0xFF));
    SX1272_Write(REG_SYNC_WORD, c->sync);
    SX1272_Write(REG_MAX_PAYLOAD, 0xFF);

    /* Півдуплекс: весь FIFO 256 байт і для TX, і для RX */
    SX1272_Write(REG_FIFO_TX_BASE, 0x00);
    SX1272_Write(REG_FIFO_RX_BASE, 0x00);

    SX1272_StartRx();
    return 0;
}

void SX1272_GetConfig(sx1272_cfg_t *c)
{
    uint32_t frf = ((uint32_t)SX1272_Read(REG_FRF_MSB) << 16) |
                   ((uint32_t)SX1272_Read(REG_FRF_MSB + 1) << 8) |
                    (uint32_t)SX1272_Read(REG_FRF_MSB + 2);
    uint8_t mc1 = SX1272_Read(REG_MODEM_CONFIG1);
    uint8_t mc2 = SX1272_Read(REG_MODEM_CONFIG2);
    uint8_t pa  = SX1272_Read(REG_PA_CONFIG);

    c->freq_hz = (uint32_t)(((uint64_t)frf * 32000000ULL) >> 19);
    c->bw   = (mc1 >> 6) & 3;
    c->cr   = (mc1 >> 3) & 7;
    c->crc  = (mc1 >> 1) & 1;
    c->sf   = mc2 >> 4;
    c->pwr  = (pa & 0x80) ? (int8_t)(2 + (pa & 0x0F)) : (int8_t)(-1 + (pa & 0x0F));
    c->pre  = ((uint16_t)SX1272_Read(REG_PREAMBLE_MSB) << 8) | SX1272_Read(REG_PREAMBLE_LSB);
    c->sync = SX1272_Read(REG_SYNC_WORD);
}

uint8_t SX1272_Init(SPI_HandleTypeDef *hspi)
{
    hs = hspi;
    nss(1);
    antsw(0);
    radio_reset();

    uint8_t ver = SX1272_Read(REG_VERSION);
    if (ver != 0x22) return ver;

    /* LoRa-режим можна вмикати тільки зі Sleep */
    SX1272_Write(REG_OPMODE, MODE_SLEEP);
    HAL_Delay(2);
    SX1272_Write(REG_OPMODE, MODE_LORA | MODE_SLEEP);
    HAL_Delay(2);

    sx1272_cfg_t def = { LORA_FREQ_HZ, LORA_BW_BITS, LORA_SF, LORA_CR_BITS,
                         LORA_TX_POWER, 8, 0x12, 1 };
    SX1272_SetConfig(&def);
    return ver;
}

void SX1272_StartRx(void)
{
    SX1272_Write(REG_OPMODE, MODE_LORA | MODE_STDBY);
    antsw(0);
    SX1272_Write(REG_FIFO_ADDR_PTR, 0x00);
    SX1272_Write(REG_IRQ_FLAGS, 0xFF);
    SX1272_Write(REG_OPMODE, MODE_LORA | MODE_RX_CONT);
}

int SX1272_Send(const uint8_t *data, uint8_t len)
{
    int rc = 0;

    SX1272_Write(REG_OPMODE, MODE_LORA | MODE_STDBY);
    SX1272_Write(REG_FIFO_ADDR_PTR, 0x00);
    SX1272_Write(REG_PAYLOAD_LENGTH, len);
    write_fifo(data, len);
    SX1272_Write(REG_IRQ_FLAGS, 0xFF);

    antsw(1);
    SX1272_Write(REG_OPMODE, MODE_LORA | MODE_TX);

    uint32_t t0 = HAL_GetTick();
    while (!(SX1272_Read(REG_IRQ_FLAGS) & IRQ_TX_DONE)) {
        if (HAL_GetTick() - t0 > 10000) { rc = -1; break; }   /* SF12, 255 байт ≈ 9 с */
    }

    SX1272_StartRx();
    return rc;
}

int SX1272_Receive(uint8_t *buf, uint8_t maxlen)
{
    uint8_t irq = SX1272_Read(REG_IRQ_FLAGS);
    if (!(irq & IRQ_RX_DONE)) return 0;

    SX1272_Write(REG_IRQ_FLAGS, 0xFF);
    if (irq & IRQ_CRC_ERR) return -1;

    int8_t snr_raw = (int8_t)SX1272_Read(REG_PKT_SNR);
    int16_t rssi = RSSI_OFFSET + SX1272_Read(REG_PKT_RSSI);
    if (snr_raw < 0) rssi += snr_raw / 4;
    last_snr  = snr_raw / 4;
    last_rssi = rssi;

    uint8_t n = SX1272_Read(REG_RX_NB_BYTES);
    if (n > maxlen) n = maxlen;
    SX1272_Write(REG_FIFO_ADDR_PTR, SX1272_Read(REG_FIFO_RX_CURRENT));
    read_fifo(buf, n);
    return n;
}

int16_t SX1272_LastRssi(void) { return last_rssi; }
int8_t  SX1272_LastSnr(void)  { return last_snr; }

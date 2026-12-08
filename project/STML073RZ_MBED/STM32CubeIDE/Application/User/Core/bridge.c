/*
 * Міст ПК <-> LoRa з командним каналом.
 *
 * ПК -> плата (рядки, закінчуються '\n'):
 *   STX "GET"                      -> STX "CFG F=.. BW=.. SF=.. CR=.. PWR=.. PRE=.. SYNC=.. CRC=.."
 *   STX "SET K=V K=V ..."          -> STX "OK"  або  STX "ERR PARAM"
 *   будь-що інше                   -> відправляється в ефір як є (без '\n')
 * плата -> ПК:
 *   STX "RX <rssi> <snr> <payload>"  прийнятий пакет
 *   STX "ERR CRC" / "ERR TX" / "ERR CMD" / "ERR PARAM"
 * STX = 0x02
 */
#include "bridge.h"
#include "sx1272.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RB_SIZE    1024            /* степінь двійки */
#define LINE_MAX   200             /* макс. корисне навантаження пакета */
#define IDLE_MS    50              /* таймаут для терміналів без '\n' */

static UART_HandleTypeDef *hu;
static volatile uint8_t  rb[RB_SIZE];
static volatile uint16_t rb_head, rb_tail;
static volatile uint32_t last_rx_tick;
static uint8_t rx_byte;

static uint8_t  line[LINE_MAX];
static uint16_t line_len;

static void uart_send(const char *s, int n)
{
    HAL_UART_Transmit(hu, (uint8_t *)s, (uint16_t)n, 1000);
}

static void send_text(const char *s)
{
    uart_send(s, (int)strlen(s));
}

static void send_cfg(void)
{
    sx1272_cfg_t c;
    char b[128];
    SX1272_GetConfig(&c);
    int n = snprintf(b, sizeof b,
        "\x02" "CFG F=%lu BW=%u SF=%u CR=%u PWR=%d PRE=%u SYNC=%u CRC=%u\n",
        (unsigned long)c.freq_hz, c.bw, c.sf, c.cr, (int)c.pwr, c.pre, c.sync, c.crc);
    uart_send(b, n);
}

static void cmd_set(char *args)
{
    sx1272_cfg_t c;
    SX1272_GetConfig(&c);                      /* починаємо з поточних значень */

    for (char *tok = strtok(args, " "); tok; tok = strtok(NULL, " ")) {
        char *eq = strchr(tok, '=');
        if (!eq) { send_text("\x02" "ERR PARAM\n"); return; }
        *eq = 0;
        long v = strtol(eq + 1, NULL, 10);
        if      (!strcmp(tok, "F"))    c.freq_hz = (uint32_t)v;
        else if (!strcmp(tok, "BW"))   c.bw   = (uint8_t)v;
        else if (!strcmp(tok, "SF"))   c.sf   = (uint8_t)v;
        else if (!strcmp(tok, "CR"))   c.cr   = (uint8_t)v;
        else if (!strcmp(tok, "PWR"))  c.pwr  = (int8_t)v;
        else if (!strcmp(tok, "PRE"))  c.pre  = (uint16_t)v;
        else if (!strcmp(tok, "SYNC")) c.sync = (uint8_t)v;
        else if (!strcmp(tok, "CRC"))  c.crc  = v ? 1 : 0;
        else { send_text("\x02" "ERR PARAM\n"); return; }
    }

    if (SX1272_SetConfig(&c) == 0) send_text("\x02" "OK\n");
    else                           send_text("\x02" "ERR PARAM\n");
}

static void handle_line(void)
{
    if (line_len == 0) return;

    if (line[0] == 0x02) {                     /* команда */
        char cmd[LINE_MAX + 1];
        uint16_t n = line_len - 1;
        memcpy(cmd, line + 1, n);
        cmd[n] = 0;
        while (n && (cmd[n - 1] == '\r' || cmd[n - 1] == ' ')) cmd[--n] = 0;

        if (!strcmp(cmd, "GET"))                 send_cfg();
        else if (!strncmp(cmd, "SET ", 4))       cmd_set(cmd + 4);
        else                                     send_text("\x02" "ERR CMD\n");
    } else {                                   /* дані в ефір */
        if (SX1272_Send(line, (uint8_t)line_len) != 0) send_text("\x02" "ERR TX\n");
    }
}

void Bridge_Init(UART_HandleTypeDef *huart, SPI_HandleTypeDef *hspi)
{
    hu = huart;
    HAL_UART_Receive_IT(hu, &rx_byte, 1);

    uint8_t ver = SX1272_Init(hspi);
    if (ver != 0x22) {
        char s[40];
        int n = snprintf(s, sizeof s, "\x02" "ERR RADIO 0x%02X\n", ver);
        while (1) { uart_send(s, n); HAL_Delay(1000); }
    }
    SX1272_StartRx();
}

void Bridge_Poll(void)
{
    /* UART -> складання рядка */
    while (rb_head != rb_tail) {
        uint8_t c = rb[rb_tail];
        rb_tail = (rb_tail + 1) & (RB_SIZE - 1);

        if (c == '\n') {
            handle_line();
            line_len = 0;
        } else {
            if (line_len >= LINE_MAX) { handle_line(); line_len = 0; }
            line[line_len++] = c;
        }
    }
    if (line_len > 0 && (HAL_GetTick() - last_rx_tick) >= IDLE_MS) {
        handle_line();
        line_len = 0;
    }

    /* LoRa -> UART */
    uint8_t r[255];
    int m = SX1272_Receive(r, sizeof r);
    if (m > 0) {
        char h[32];
        for (int i = 0; i < m; i++) if (r[i] == '\n') r[i] = ' ';
        int hn = snprintf(h, sizeof h, "\x02" "RX %d %d ",
                          (int)SX1272_LastRssi(), (int)SX1272_LastSnr());
        uart_send(h, hn);
        uart_send((char *)r, m);
        uart_send("\n", 1);
    } else if (m < 0) {
        send_text("\x02" "ERR CRC\n");
    }
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (hu && huart->Instance == hu->Instance) {
        uint16_t next = (rb_head + 1) & (RB_SIZE - 1);
        if (next != rb_tail) { rb[rb_head] = rx_byte; rb_head = next; }
        last_rx_tick = HAL_GetTick();
        HAL_UART_Receive_IT(hu, &rx_byte, 1);
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (hu && huart->Instance == hu->Instance) {
        __HAL_UART_CLEAR_OREFLAG(huart);
        HAL_UART_Receive_IT(hu, &rx_byte, 1);
    }
}


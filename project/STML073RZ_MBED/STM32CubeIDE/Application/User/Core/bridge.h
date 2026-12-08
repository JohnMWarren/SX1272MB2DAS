#ifndef BRIDGE_H
#define BRIDGE_H

#include "main.h"

/* Ініціалізація UART-RX, радіо і моста. При помилці радіо зависає, шлючи "ERR RADIO" */
void Bridge_Init(UART_HandleTypeDef *huart, SPI_HandleTypeDef *hspi);
/* Викликати в while(1) */
void Bridge_Poll(void);

#endif

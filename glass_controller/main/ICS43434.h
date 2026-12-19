#pragma once
#include "esp_err.h"
#include "driver/gpio.h"
#include <stddef.h>
#include <stdint.h>

/* ICS-43434 wiring: SCK=GPIO2, WS=GPIO15, SD=GPIO16; LR=GND (left). */
#define ICS43434_SCK_IO GPIO_NUM_2
#define ICS43434_WS_IO  GPIO_NUM_15
#define ICS43434_SD_IO  GPIO_NUM_16

esp_err_t ics43434_init(void);
void ics43434_flush(void);
int ics43434_read(int16_t *samples, size_t count, uint32_t timeout_ms);

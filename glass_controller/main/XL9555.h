#pragma once
#include "esp_err.h"
#include <stdint.h>
esp_err_t xl9555_init(void);
esp_err_t xl9555_read_keys(uint8_t *keys);

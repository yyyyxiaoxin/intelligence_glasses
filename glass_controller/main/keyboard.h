#pragma once
#include "esp_err.h"
enum { KEY_NONE=0, KEY1=1, KEY2=2, KEY3=3 };
esp_err_t keyboard_init(void);
int keyboard_get(void);

#pragma once
#include "esp_err.h"
esp_err_t oled_init(void);
void oled_clear(void);
void oled_text(int row, int col, const char *s);
void oled_utf8_text(int x, int page, const char *s);
void oled_utf8_block(int first_page, const char *s);
void oled_flush(void);

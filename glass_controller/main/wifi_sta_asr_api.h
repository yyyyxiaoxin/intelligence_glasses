#pragma once
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
/* Full current transcript snapshot, including interim results; do not append.
   Called on WebSocket task during streaming: never call asr_stop here. */
typedef void (*asr_text_cb_t)(const char *text);
esp_err_t wifi_sta_start(void);
bool wifi_sta_connected(void);
esp_err_t asr_start(asr_text_cb_t cb);
esp_err_t asr_push_pcm(const int16_t *samples, size_t count);
esp_err_t asr_stop(void);

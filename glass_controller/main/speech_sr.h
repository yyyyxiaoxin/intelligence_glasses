#pragma once

#include "esp_err.h"
#include <stdbool.h>

typedef enum {
    VOICE_CMD_START_RECORDING = 0,
    VOICE_CMD_STOP_RECORDING,
    VOICE_CMD_IMU_PAGE,
    VOICE_CMD_HOME,
} voice_command_t;

typedef void (*speech_command_cb_t)(voice_command_t command, const char *text);

esp_err_t speech_sr_start(speech_command_cb_t callback);
void speech_sr_set_cloud_recording(bool enabled);

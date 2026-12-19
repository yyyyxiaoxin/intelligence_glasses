#include "speech_sr.h"
#include "ICS43434.h"
#include "esp_log.h"
#include "esp_process_sdkconfig.h"
#include "model_path.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "wifi_sta_asr_api.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "SPEECH_SR";
static speech_command_cb_t command_cb;
static esp_wn_iface_t *wn;
static model_iface_data_t *wn_data;
static esp_mn_iface_t *mn;
static model_iface_data_t *mn_data;
static volatile bool running;
static volatile bool command_mode;
static volatile bool cloud_recording;

/* Legacy text matching is disabled until the final MultiNet vocabulary is selected. */
#if 0
static void dispatch_command(const char *text)
{
    if (!command_cb || !text) return;
    /* MultiNet's result string is configurable with the model. Accept the
       natural Chinese phrases used by the product and useful ASCII aliases. */
    if (strstr(text, "开始") || strstr(text, "录音") || strstr(text, "识别") || strstr(text, "start"))
        command_cb(VOICE_CMD_START_RECORDING, text);
    else if (strstr(text, "停止") || strstr(text, "结束") || strstr(text, "stop"))
        command_cb(VOICE_CMD_STOP_RECORDING, text);
    else if (strstr(text, "姿态") || strstr(text, "陀螺仪") || strstr(text, "imu"))
        command_cb(VOICE_CMD_IMU_PAGE, text);
    else if (strstr(text, "主页") || strstr(text, "返回") || strstr(text, "home"))
        command_cb(VOICE_CMD_HOME, text);
    else
        ESP_LOGW(TAG, "unmapped MultiNet result: %s", text);
}
#endif

static void dispatch_command_id(int id, const char *text)
{
    if (!command_cb) return;
    switch (id) {
    case 1: command_cb(VOICE_CMD_IMU_PAGE, text); break;       /* cha kan zi tai */
    case 2: command_cb(VOICE_CMD_HOME, text); break;           /* fan hui zhu ye */
    case 3: command_cb(VOICE_CMD_START_RECORDING, text); break; /* kai shi lu yin */
    case 4: command_cb(VOICE_CMD_STOP_RECORDING, text); break; /* ting zhi lu yin */
    default: ESP_LOGW(TAG, "unmapped MultiNet command id: %d", id); break;
    }
}

static void speech_task(void *arg)
{
    (void)arg;
    const int chunk = wn->get_samp_chunksize(wn_data);
    int16_t samples[chunk];
    ESP_LOGI(TAG, "WakeNet chunk=%d, command listener ready", chunk);
    while (running) {
        int n = ics43434_read(samples, (size_t)chunk, 1000);
        if (n != chunk) continue;
        if (cloud_recording) {
            esp_err_t e = asr_push_pcm(samples, (size_t)n);
            if (e != ESP_OK) ESP_LOGW(TAG, "cloud ASR audio send failed: %s", esp_err_to_name(e));
        }
        if (!command_mode) {
            if (wn->detect(wn_data, samples) == WAKENET_DETECTED) {
                command_mode = true;
                mn->clean(mn_data);
                ESP_LOGI(TAG, "wake word detected; listening for command");
            }
            continue;
        }
        esp_mn_state_t state = mn->detect(mn_data, samples);
        if (state == ESP_MN_STATE_DETECTED) {
            esp_mn_results_t *result = mn->get_results(mn_data);
            if (result && result->num > 0) {
                ESP_LOGI(TAG, "MultiNet command=%d phrase=%d text=%s prob=%f",
                         result->command_id[0], result->phrase_id[0], result->string,
                         result->prob[0]);
                dispatch_command_id(result->command_id[0], result->string);
            }
            mn->clean(mn_data);
            continue;
        }
        if (state == ESP_MN_STATE_TIMEOUT) {
            ESP_LOGD(TAG, "command listener rearmed");
            mn->clean(mn_data);
        }
    }
    vTaskDelete(NULL);
}

void speech_sr_set_cloud_recording(bool enabled)
{
    cloud_recording = enabled;
}

esp_err_t speech_sr_start(speech_command_cb_t callback)
{
    srmodel_list_t *models = esp_srmodel_init("model");
    if (!models) return ESP_ERR_NOT_FOUND;
    ESP_LOGI(TAG, "speech models loaded");
    char *wn_name = esp_srmodel_filter(models, ESP_WN_PREFIX, NULL);
    char *mn_name = esp_srmodel_filter(models, ESP_MN_PREFIX, ESP_MN_CHINESE);
    ESP_LOGI(TAG, "model names: wake=%s multi=%s", wn_name ? wn_name : "<null>", mn_name ? mn_name : "<null>");
    if (!wn_name || !mn_name) return ESP_ERR_NOT_FOUND;
    wn = (esp_wn_iface_t *)esp_wn_handle_from_name(wn_name);
    ESP_LOGI(TAG, "WakeNet interface=%p", wn);
    mn = esp_mn_handle_from_name(mn_name);
    ESP_LOGI(TAG, "MultiNet interface=%p", mn);
    if (!wn || !mn) return ESP_ERR_NOT_FOUND;
    wn_data = wn->create(wn_name, DET_MODE_95);
    ESP_LOGI(TAG, "WakeNet data=%p", wn_data);
    mn_data = mn->create(mn_name, 6000);
    ESP_LOGI(TAG, "MultiNet data=%p", mn_data);
    if (!wn_data || !mn_data) return ESP_ERR_NO_MEM;
    /* MultiNet7 loads its compiled FST vocabulary from the model partition.
       commands_cn.txt IDs: 1=IMU, 2=home, 3=start, 4=stop. */
    mn->print_active_speech_commands(mn_data);
    command_cb = callback;
    running = true;
    if (xTaskCreatePinnedToCore(speech_task, "speech_sr", 12288, NULL, 6, NULL, 1) != pdPASS) {
        running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

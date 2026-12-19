#include "wifi_sta_asr_api.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "nvs_flash.h"
#include "esp_websocket_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "mbedtls/md.h"
#include "mbedtls/base64.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <stdio.h>

#include "project_secrets.h"
#define RTASR_URL "wss://office-api-ast-dx.iflyaisol.com/ast/communicate/v1"
#define BIT_CONNECTED BIT0
#define BIT_DONE      BIT1
#define BIT_FAILED    BIT2
#define BIT_STARTED   BIT3

static const char *TAG = "RTASR";
esp_err_t glass_ble_start(const wifi_config_t *fallback);
static bool time_synced;
static bool session_closing;
static asr_text_cb_t result_callback;
static esp_websocket_client_handle_t ws;
static EventGroupHandle_t events;
static SemaphoreHandle_t send_mutex;
static char session_id[128];
static char final_text[512];
static char partial_text[512];
static char live_text[1024];
static unsigned pcm_frames_sent;
static char ws_text_buffer[4096];
static size_t ws_text_used;

esp_err_t wifi_sta_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    wifi_config_t config = {0};
    strncpy((char *)config.sta.ssid, WIFI_SSID, sizeof(config.sta.ssid) - 1);
    strncpy((char *)config.sta.password, WIFI_PASSWORD, sizeof(config.sta.password) - 1);
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    return glass_ble_start(&config);
}

static void sync_clock(void)
{
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
    for (int i = 0; i < 30; ++i) {
        if (time(NULL) > 1700000000) {
            time_synced = true;
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static char *base64_encode(const uint8_t *input, size_t length)
{
    size_t output_length = 0;
    mbedtls_base64_encode(NULL, 0, &output_length, input, length);
    char *output = malloc(output_length + 1);
    if (output == NULL || mbedtls_base64_encode((uint8_t *)output, output_length + 1,
                                                 &output_length, input, length) != 0) {
        free(output);
        return NULL;
    }
    output[output_length] = '\0';
    return output;
}

static bool query_escape(const char *input, char *output, size_t capacity)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const uint8_t *p = (const uint8_t *)input; *p; ++p) {
        bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                     (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' ||
                     *p == '.' || *p == '~';
        size_t need = plain ? 1 : 3;
        if (used + need + 1 > capacity) return false;
        if (plain) {
            output[used++] = (char)*p;
        } else {
            output[used++] = '%';
            output[used++] = hex[*p >> 4];
            output[used++] = hex[*p & 0x0f];
        }
    }
    output[used] = '\0';
    return true;
}

static void make_session_id(void)
{
    for (int i = 0; i < 16; ++i) {
        snprintf(session_id + i * 2, 3, "%02x", (unsigned)(esp_random() & 0xff));
    }
}

static char *make_rtasr_url(void)
{
    setenv("TZ", "CST-8", 1);
    tzset();
    time_t now = time(NULL);
    struct tm local_time;
    if (localtime_r(&now, &local_time) == NULL) return NULL;
    char utc[40];
    if (strftime(utc, sizeof(utc), "%Y-%m-%dT%H:%M:%S+0800", &local_time) == 0) return NULL;

    const char *keys[] = {"accessKeyId", "appId", "audio_encode", "lang", "samplerate", "utc", "uuid"};
    const char *values[] = {XFYUN_API_KEY, XFYUN_APPID, "pcm_s16le", "autodialect", "16000", utc, session_id};
    char signed_params[768] = {0};
    size_t used = 0;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        char ek[64], ev[96];
        if (!query_escape(keys[i], ek, sizeof(ek)) || !query_escape(values[i], ev, sizeof(ev))) return NULL;
        int n = snprintf(signed_params + used, sizeof(signed_params) - used,
                         "%s%s=%s", i ? "&" : "", ek, ev);
        if (n < 0 || (size_t)n >= sizeof(signed_params) - used) return NULL;
        used += (size_t)n;
    }

    uint8_t digest[20];
    const mbedtls_md_info_t *sha1 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    if (sha1 == NULL || mbedtls_md_hmac(sha1, (const uint8_t *)XFYUN_API_SECRET,
                                         strlen(XFYUN_API_SECRET), (const uint8_t *)signed_params,
                                         used, digest) != 0) return NULL;
    char *signature = base64_encode(digest, sizeof(digest));
    if (signature == NULL) return NULL;

    /* These values are short; keep this temporary stack storage bounded. */
    char encoded[7][128];
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        if (!query_escape(values[i], encoded[i], sizeof(encoded[i]))) {
            free(signature);
            return NULL;
        }
    }
    char encoded_signature[128];
    if (!query_escape(signature, encoded_signature, sizeof(encoded_signature))) {
        free(signature);
        return NULL;
    }
    free(signature);

    /* Keep enough room for the escaped query fields and signature. */
    char *url = malloc(2300);
    if (url == NULL) return NULL;
    int url_len = snprintf(url, 2300,
             RTASR_URL "?appId=%s&accessKeyId=%s&utc=%s&lang=%s&audio_encode=%s&samplerate=%s&uuid=%s&signature=%s",
             encoded[1], encoded[0], encoded[5], encoded[3], encoded[2], encoded[4], encoded[6], encoded_signature);
    if (url_len < 0 || url_len >= 2300) {
        free(url);
        return NULL;
    }
    return url;
}

static void append_text(char *dst, size_t size, const char *src)
{
    /* Retain recent text instead of freezing the display when the buffer fills.
       Trim only at UTF-8 boundaries so Chinese glyphs remain intact. */
    size_t incoming = strlen(src);
    if (incoming >= size) {
        src += incoming - (size - 1);
        while (((unsigned char)*src & 0xc0) == 0x80) ++src;
        incoming = strlen(src);
        dst[0] = '\0';
    }
    size_t len = strlen(dst);
    if (len + incoming >= size) {
        size_t drop = len + incoming - (size - 1);
        while (drop < len && ((unsigned char)dst[drop] & 0xc0) == 0x80) ++drop;
        memmove(dst, dst + drop, len - drop + 1);
    }
    strcat(dst, src);
}

static void parse_rtasr_message(const char *message)
{
    cJSON *root = cJSON_Parse(message);
    if (root == NULL) {
        ESP_LOGW(TAG, "ignored non-JSON text message");
        return;
    }
    cJSON *code = cJSON_GetObjectItem(root, "code");
    if (code != NULL && code->valueint != 0) {
        cJSON *why = cJSON_GetObjectItem(root, "message");
        ESP_LOGE(TAG, "server error code=%d message=%s", code->valueint,
                 cJSON_IsString(why) ? why->valuestring : "unknown");
        if (events != NULL) xEventGroupSetBits(events, BIT_FAILED);
        cJSON_Delete(root);
        return;
    }

    cJSON *data = cJSON_GetObjectItem(root, "data");
    cJSON *action = cJSON_GetObjectItem(root, "action");
    cJSON *data_action = data ? cJSON_GetObjectItem(data, "action") : NULL;
    cJSON *started_action = cJSON_IsString(action) ? action : data_action;
    if (cJSON_IsString(started_action) && strcmp(started_action->valuestring, "started") == 0) {
        cJSON *server_id = cJSON_GetObjectItem(root, "sessionId");
        if (!cJSON_IsString(server_id) && data != NULL) {
            server_id = cJSON_GetObjectItem(data, "sessionId");
        }
        if (cJSON_IsString(server_id) && server_id->valuestring[0]) {
            snprintf(session_id, sizeof(session_id), "%s", server_id->valuestring);
        }
        ESP_LOGI(TAG, "RTASR session started: %s", session_id);
        if (events != NULL) xEventGroupSetBits(events, BIT_STARTED);
        cJSON_Delete(root);
        return;
    }

    /* RTASR currently returns the IAT-compatible result under data.cn.st.
       Keep a fallback for deployments that wrap it in data.result. */
    cJSON *result = data ? cJSON_GetObjectItem(data, "result") : NULL;
    cJSON *result_data = cJSON_IsObject(result) ? result : data;
    cJSON *cn = result_data ? cJSON_GetObjectItem(result_data, "cn") : NULL;
    cJSON *st = cn ? cJSON_GetObjectItem(cn, "st") : NULL;
    cJSON *type = st ? cJSON_GetObjectItem(st, "type") : NULL;
    char phrase[256] = {0};
    cJSON *rt = st ? cJSON_GetObjectItem(st, "rt") : NULL;
    if (cJSON_IsArray(rt)) {
        cJSON *rt_item;
        cJSON_ArrayForEach(rt_item, rt) {
            cJSON *ws_array = cJSON_GetObjectItem(rt_item, "ws");
            cJSON *ws_item;
            cJSON_ArrayForEach(ws_item, ws_array) {
                cJSON *cw = cJSON_GetObjectItem(ws_item, "cw");
                cJSON *word;
                cJSON_ArrayForEach(word, cw) {
                    cJSON *w = cJSON_GetObjectItem(word, "w");
                    if (cJSON_IsString(w)) append_text(phrase, sizeof(phrase), w->valuestring);
                }
            }
        }
    }
    if (phrase[0]) {
        if (cJSON_IsString(type) && strcmp(type->valuestring, "0") == 0) {
            append_text(final_text, sizeof(final_text), phrase);
            partial_text[0] = '\0';
        } else {
            snprintf(partial_text, sizeof(partial_text), "%s", phrase);
        }
        ESP_LOGI(TAG, "recognized so far: %s%s", final_text, partial_text);
        snprintf(live_text, sizeof(live_text), "%s%s", final_text, partial_text);
        if (result_callback != NULL) result_callback(live_text);
    }
    cJSON *last = result_data ? cJSON_GetObjectItem(result_data, "ls") : NULL;
    cJSON *result_action = result_data ? cJSON_GetObjectItem(result_data, "action") : NULL;
    cJSON *effective_action = cJSON_IsString(action) ? action : result_action;
    if ((cJSON_IsTrue(last)) || (cJSON_IsString(effective_action) &&
        (strcmp(effective_action->valuestring, "finished") == 0 ||
         strcmp(effective_action->valuestring, "ended") == 0))) {
        if (events != NULL) xEventGroupSetBits(events, BIT_DONE);
    }
    cJSON_Delete(root);
}

static void websocket_event(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    (void)arg;
    (void)base;
    esp_websocket_event_data_t *data = event_data;
    if (id == WEBSOCKET_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "WebSocket connected; waiting for RTASR started response");
        ws_text_used = 0;
        if (events != NULL) xEventGroupSetBits(events, BIT_CONNECTED);
    } else if (id == WEBSOCKET_EVENT_DATA && data != NULL && data->op_code == 0x1) {
        if (data->payload_offset == 0) ws_text_used = 0;
        if (data->data_len > 0 && ws_text_used + (size_t)data->data_len < sizeof(ws_text_buffer)) {
            memcpy(ws_text_buffer + ws_text_used, data->data_ptr, (size_t)data->data_len);
            ws_text_used += (size_t)data->data_len;
        } else if (data->data_len > 0) {
            ESP_LOGW(TAG, "RTASR text response too large; discarded");
            ws_text_used = 0;
        }
        if (data->fin && ws_text_used > 0) {
            ws_text_buffer[ws_text_used] = '\0';
            ESP_LOGI(TAG, "response: %s", ws_text_buffer);
            parse_rtasr_message(ws_text_buffer);
            ws_text_used = 0;
        }
    } else if (id == WEBSOCKET_EVENT_DATA && data != NULL) {
        ESP_LOGW(TAG, "ignoring WebSocket frame opcode=0x%x len=%d offset=%d total=%d",
                 data->op_code, data->data_len, data->payload_offset, data->payload_len);
    } else if (id == WEBSOCKET_EVENT_ERROR || id == WEBSOCKET_EVENT_DISCONNECTED) {
        ESP_LOGE(TAG, "WebSocket %s (closing=%d, pcm_frames=%u)",
                 id == WEBSOCKET_EVENT_ERROR ? "error" : "disconnected",
                 session_closing, pcm_frames_sent);
        if (events != NULL) xEventGroupSetBits(events, BIT_FAILED);
    }
}

esp_err_t asr_start(asr_text_cb_t callback)
{
    if (!wifi_sta_connected()) return ESP_ERR_INVALID_STATE;
    if (ws != NULL || events != NULL) return ESP_ERR_INVALID_STATE;
    if (!time_synced) sync_clock();
    if (!time_synced) return ESP_ERR_TIMEOUT;
    if (send_mutex == NULL) send_mutex = xSemaphoreCreateMutex();
    if (send_mutex == NULL) return ESP_ERR_NO_MEM;

    result_callback = callback;
    session_closing = false;
    pcm_frames_sent = 0;
    final_text[0] = partial_text[0] = '\0';
    make_session_id();
    events = xEventGroupCreate();
    char *url = make_rtasr_url();
    if (events == NULL || url == NULL) {
        free(url);
        if (events != NULL) {
            vEventGroupDelete(events);
            events = NULL;
        }
        return ESP_ERR_NO_MEM;
    }

    esp_websocket_client_config_t config = {
        .uri = url,
        .buffer_size = 4096,
        .task_stack = 8192,
        .disable_auto_reconnect = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .network_timeout_ms = 10000,
        .reconnect_timeout_ms = 10000,
    };
    ws = esp_websocket_client_init(&config);
    free(url);
    if (ws == NULL) {
        vEventGroupDelete(events);
        events = NULL;
        return ESP_FAIL;
    }
    esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, websocket_event, NULL);
    esp_err_t err = esp_websocket_client_start(ws);
    if (err != ESP_OK) {
        esp_websocket_client_destroy(ws);
        ws = NULL;
        vEventGroupDelete(events);
        events = NULL;
        return err;
    }
    EventBits_t bits = xEventGroupWaitBits(events, BIT_STARTED | BIT_FAILED,
                                            pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));
    if (!(bits & BIT_STARTED) || (bits & BIT_FAILED)) {
        ESP_LOGE(TAG, "RTASR session did not start (event bits=0x%lx)", (unsigned long)bits);
        esp_websocket_client_stop(ws);
        esp_websocket_client_destroy(ws);
        ws = NULL;
        vEventGroupDelete(events);
        events = NULL;
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t asr_push_pcm(const int16_t *samples, size_t count)
{
    if (send_mutex == NULL || xSemaphoreTake(send_mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t err = ESP_OK;
    if (session_closing || ws == NULL || !esp_websocket_client_is_connected(ws)) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        int sent = esp_websocket_client_send_bin(ws, (const char *)samples,
                                                  count * sizeof(*samples), 5000);
        if (sent < 0) {
            ESP_LOGE(TAG, "PCM send failed: samples=%u bytes=%u ret=%d",
                     (unsigned)count, (unsigned)(count * sizeof(*samples)), sent);
            err = ESP_FAIL;
        } else {
            ++pcm_frames_sent;
            if (pcm_frames_sent == 1 || (pcm_frames_sent % 25U) == 0) {
                ESP_LOGI(TAG, "PCM sent: frame=%u bytes=%u",
                         pcm_frames_sent, (unsigned)(count * sizeof(*samples)));
            }
        }
    }
    xSemaphoreGive(send_mutex);
    return err;
}

esp_err_t asr_stop(void)
{
    if (send_mutex == NULL || xSemaphoreTake(send_mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (ws == NULL) {
        xSemaphoreGive(send_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    session_closing = true;
    if (pcm_frames_sent == 0) {
        ESP_LOGE(TAG, "no PCM frames were sent; aborting RTASR session (check ICS-43434 wiring/I2S)");
        xSemaphoreGive(send_mutex);
        esp_websocket_client_stop(ws);
        esp_websocket_client_destroy(ws);
        ws = NULL;
        vEventGroupDelete(events);
        events = NULL;
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "sending RTASR end; PCM frames sent=%u", pcm_frames_sent);
    char end_message[180];
    int end_len = snprintf(end_message, sizeof(end_message),
                           "{\"end\":true,\"sessionId\":\"%s\"}", session_id);
    if (end_len < 0 || end_len >= (int)sizeof(end_message)) {
        xSemaphoreGive(send_mutex);
        return ESP_ERR_INVALID_SIZE;
    }
    int sent = esp_websocket_client_send_text(ws, end_message, end_len, 5000);
    xSemaphoreGive(send_mutex);
    if (sent < 0) ESP_LOGE(TAG, "failed to send RTASR end message");

    EventBits_t bits = xEventGroupWaitBits(events, BIT_DONE | BIT_FAILED,
                                            pdFALSE, pdFALSE, pdMS_TO_TICKS(20000));
    snprintf(live_text, sizeof(live_text), "%s%s", final_text, partial_text);
    const char *text = live_text;
    ESP_LOGI(TAG, "final ASR text: %s", text[0] ? text : "<empty>");
    if (result_callback != NULL && text[0]) result_callback(text);

    xSemaphoreTake(send_mutex, portMAX_DELAY);
    esp_websocket_client_stop(ws);
    esp_websocket_client_destroy(ws);
    ws = NULL;
    vEventGroupDelete(events);
    events = NULL;
    xSemaphoreGive(send_mutex);
    return (bits & BIT_DONE) ? ESP_OK : ESP_FAIL;
}

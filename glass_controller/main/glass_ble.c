#include <string.h>
#include <stdatomic.h>
#include "esp_blufi_api.h"
#include "esp_blufi.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "nvs.h"
#include "blufi_example.h"
#include "wifi_sta_asr_api.h"

static const char *TAG = "GLASS_BLE";
static atomic_bool linked, online;
static QueueHandle_t requests;
static wifi_config_t pending;
static bool invalid;
static int64_t deadline;
static bool window_open(void) { return esp_timer_get_time() < deadline; }
bool wifi_sta_connected(void) { return online; }

static void report(void)
{
    wifi_ap_record_t ap;
    if (!linked) return;
    if (online && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        esp_blufi_extra_info_t info = {.sta_ssid = ap.ssid, .sta_ssid_len = strnlen((char *)ap.ssid, 32)};
        esp_blufi_send_wifi_conn_report(WIFI_MODE_STA, ESP_BLUFI_STA_CONN_SUCCESS, 0, &info);
    } else {
        esp_blufi_send_wifi_conn_report(WIFI_MODE_STA, ESP_BLUFI_STA_CONNECTING, 0, NULL);
    }
}

static void ble_event(esp_blufi_cb_event_t e, esp_blufi_cb_param_t *p)
{
    wifi_config_t scan = {0};
    switch (e) {
    case ESP_BLUFI_EVENT_INIT_FINISH:
        esp_blufi_adv_start();
        ESP_LOGI(TAG, "BLUFI-Glass ready for 180 seconds");
        break;
    case ESP_BLUFI_EVENT_BLE_CONNECT:
        esp_blufi_adv_stop();
        invalid = false;
        memset(&pending, 0, sizeof pending);
        if (blufi_security_init() != 0 || !window_open()) { esp_blufi_disconnect(); break; }
        linked = true;
        break;
    case ESP_BLUFI_EVENT_BLE_DISCONNECT:
        linked = false;
        memset(&pending, 0, sizeof pending);
        blufi_security_deinit();
        if (window_open()) esp_blufi_adv_start();
        break;
    case ESP_BLUFI_EVENT_GET_WIFI_LIST:
        if (linked && xQueueSend(requests, &scan, 0) != pdTRUE)
            esp_blufi_send_error_info(ESP_BLUFI_WIFI_SCAN_FAIL);
        break;
    case ESP_BLUFI_EVENT_RECV_STA_SSID:
        if (!p->sta_ssid.ssid_len || p->sta_ssid.ssid_len > 32) invalid = true;
        else {
            memset(pending.sta.ssid, 0, 32);
            memcpy(pending.sta.ssid, p->sta_ssid.ssid, p->sta_ssid.ssid_len);
        }
        break;
    case ESP_BLUFI_EVENT_RECV_STA_PASSWD:
        if (p->sta_passwd.passwd_len > 63) invalid = true;
        else {
            memset(pending.sta.password, 0, 64);
            if (p->sta_passwd.passwd_len)
                memcpy(pending.sta.password, p->sta_passwd.passwd, p->sta_passwd.passwd_len);
        }
        break;
    case ESP_BLUFI_EVENT_REQ_CONNECT_TO_AP:
        pending.sta.threshold.authmode = pending.sta.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        if (!linked || !window_open() || invalid || !pending.sta.ssid[0] ||
            xQueueSend(requests, &pending, 0) != pdTRUE)
            esp_blufi_send_error_info(ESP_BLUFI_DATA_FORMAT_ERROR);
        break;
    case ESP_BLUFI_EVENT_GET_WIFI_STATUS: report(); break;
    case ESP_BLUFI_EVENT_RECV_SLAVE_DISCONNECT_BLE: esp_blufi_disconnect(); break;
    default: break;
    }
}

static esp_blufi_callbacks_t callbacks = {
    .event_cb = ble_event, .negotiate_data_handler = blufi_dh_negotiate_data_handler,
    .encrypt_func = blufi_aes_encrypt, .decrypt_func = blufi_aes_decrypt,
    .checksum_func = blufi_crc_checksum
};

static void network_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    online = base == IP_EVENT;
}

static void scan_networks(void)
{
    static wifi_ap_record_t aps[16];
    static esp_blufi_ap_record_t list[16];
    uint16_t count = 16;
    if (!online) esp_wifi_disconnect();
    if (esp_wifi_scan_start(NULL, true) != ESP_OK ||
        esp_wifi_scan_get_ap_records(&count, aps) != ESP_OK || !count) {
        esp_blufi_send_error_info(ESP_BLUFI_WIFI_SCAN_FAIL);
        return;
    }
    for (int i = 0; i < count; ++i) {
        memcpy(list[i].ssid, aps[i].ssid, sizeof list[i].ssid);
        list[i].rssi = aps[i].rssi;
    }
    if (linked) esp_blufi_send_wifi_list(count, list);
}

static wifi_config_t known;
static nvs_handle_t store;
static void apply_network(wifi_config_t *cfg)
{
    online = false;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, cfg);
    esp_wifi_connect();
}

static void worker(void *arg)
{
    bool closed = false, testing = false, reported = false;
    int64_t retry = esp_timer_get_time() + 12000000;
    wifi_config_t request, candidate;
    apply_network(&known);
    for (;;) {
        if (xQueueReceive(requests, &request, pdMS_TO_TICKS(250))) {
            if (!request.sta.ssid[0]) {
                scan_networks();
                if (!online) esp_wifi_connect();
            } else {
                candidate = request;
                apply_network(&candidate);
                testing = true;
                reported = false;
                retry = esp_timer_get_time() + 18000000;
            }
        }
        if (online && !reported) {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) continue;
            if (testing) {
                if (strncmp((char *)candidate.sta.ssid, (char *)ap.ssid, 32)) continue;
                known = candidate;
                if (nvs_set_blob(store, "sta", &known, sizeof known) != ESP_OK || nvs_commit(store) != ESP_OK)
                    ESP_LOGE(TAG, "Wi-Fi settings not persisted");
                testing = false;
            }
            ESP_LOGI(TAG, "Wi-Fi got IP");
            report();
            reported = true;
        }
        if (!online) {
            reported = false;
            if (esp_timer_get_time() >= retry) {
                if (testing) {
                    testing = false;
                    ESP_LOGW(TAG, "Restoring previous network");
                    apply_network(&known);
                } else esp_wifi_connect();
                retry = esp_timer_get_time() + 12000000;
            }
        }
        if (!closed && !window_open()) {
            closed = true;
            esp_blufi_adv_stop();
            if (linked) esp_blufi_disconnect();
        }
    }
}

esp_err_t glass_ble_start(const wifi_config_t *fallback)
{
    requests = xQueueCreate(2, sizeof(wifi_config_t));
    if (!requests) return ESP_ERR_NO_MEM;
    ESP_ERROR_CHECK(nvs_open("glass_wifi", NVS_READWRITE, &store));
    size_t size = sizeof known;
    if (nvs_get_blob(store, "sta", &known, &size) != ESP_OK || size != sizeof known) known = *fallback;
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, network_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_blufi_controller_init());
    deadline = esp_timer_get_time() + 180000000;
    ESP_ERROR_CHECK(esp_blufi_host_and_cb_init(&callbacks));
    return xTaskCreate(worker, "wifi_control", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

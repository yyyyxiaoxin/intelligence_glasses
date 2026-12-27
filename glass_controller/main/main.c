#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "bsp.h"
#include "glass_io.h"
#include "OLED.h"
#include "MPU6050.h"
#include "ICS43434.h"
#include "wifi_sta_asr_api.h"
#include "speech_sr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_now.h"
#include "esp_wifi.h"

#include "project_secrets.h"
#ifndef DEMO_LEFT_MAC
#define DEMO_LEFT_MAC {0}
#endif
static const uint8_t left_mac[6] = DEMO_LEFT_MAC;
typedef struct __attribute__((packed)) {
    uint32_t magic;
    int64_t sample_us;
    int16_t axes[6];
} head_frame_t;

#include "voice_wire.h"
#ifdef DEMO_RADIO_KEY
static QueueHandle_t remote_commands;
static void receive_control(const esp_now_recv_info_t *info,const uint8_t *data,int len)
{
    if(len!=sizeof(voice_packet_t) || memcmp(info->src_addr,left_mac,6))return;
    voice_packet_t req;
    memcpy(&req,data,sizeof(req));
    if(req.magic==VOICE_MAGIC && remote_commands)xQueueSend(remote_commands,&req,0);
}
static void respond(uint32_t id,unsigned op,const char *text)
{
    voice_packet_t r={.magic=VOICE_MAGIC,.id=id,.op=op};
    if(text && strlen(text)<sizeof(r.text))strcpy(r.text,text);
    else if(text)r.op=V_FAILED;
    esp_now_send(left_mac,(uint8_t*)&r,sizeof(r));
}
#endif
static void send_head(const mpu6050_raw_data_t *raw, int64_t stamp)
{
    static bool ready;
    static const uint8_t unset[6] = {0};
    if (!wifi_sta_connected() || memcmp(left_mac, unset, 6) == 0) return;
    if (!ready) {
        esp_now_peer_info_t peer = {.ifidx=WIFI_IF_STA};
        memcpy(peer.peer_addr, left_mac, sizeof(left_mac));
        if (esp_now_init() != ESP_OK) return;
#ifdef DEMO_RADIO_KEY
        static const uint8_t key[16]=DEMO_RADIO_KEY;
        memcpy(peer.lmk,key,16);
        peer.encrypt=true;
        esp_now_register_recv_cb(receive_control);
#endif
        if (esp_now_add_peer(&peer) != ESP_OK) {
            esp_now_deinit();
            return;
        }
        ready = true;
        ESP_LOGI("HEAD", "ESP-NOW ready");
    }
    head_frame_t frame = {0x31444847, stamp,
        {raw->ax,raw->ay,raw->az,raw->gx,raw->gy,raw->gz}};
    esp_now_send(left_mac, (const uint8_t *)&frame, sizeof(frame));
}

static const char *TAG = "GLASSES";
static bool recording, stopping, stop_requested, imu_page;
static char transcript[1024], previous[1024];
static bool imu_ok;
static mpu6050_data_t latest;

static SemaphoreHandle_t ui_mutex;
static QueueHandle_t command_queue;

/* Called with a full snapshot including provisional corrections.
   Never close WebSocket from its own event callback. */
static void asr_text(const char *s)
{
    ESP_LOGI(TAG, "recognized text: %s", s);
    xSemaphoreTake(ui_mutex, portMAX_DELAY);
    snprintf(transcript, sizeof(transcript), "%s", s);
    if (recording && strstr(s, "\xE5\x81\x9C\xE6\xAD\xA2\xE5\xBD\x95\xE9\x9F\xB3"))
        stop_requested = true;
    xSemaphoreGive(ui_mutex);
}

static void voice_command(voice_command_t command, const char *text)
{
    ESP_LOGI(TAG, "voice command: %s", text ? text : "<none>");
    if (xQueueSend(command_queue, &command, 0) != pdTRUE)
        ESP_LOGW(TAG, "control queue full; command dropped");
}

void glass_key_action(int action)
{
    xSemaphoreTake(ui_mutex, portMAX_DELAY);
    bool rec = recording, imu = imu_page;
    xSemaphoreGive(ui_mutex);
    if (action == 3) return;
    if (action == 0 && !rec && imu) voice_command(VOICE_CMD_HOME, "key home");
    voice_command(action == 0 ? (rec ? VOICE_CMD_STOP_RECORDING : VOICE_CMD_START_RECORDING)
                  : action == 1 && !imu ? VOICE_CMD_IMU_PAGE : VOICE_CMD_HOME, "IO7");
}

void glass_snapshot(cJSON *out)
{
    char last[801];
    xSemaphoreTake(ui_mutex, portMAX_DELAY);
    bool imu=imu_page, rec=recording, ok=imu_ok;
    mpu6050_data_t d=latest;
    const char *s=transcript[0] ? transcript : previous;
    size_t n=strlen(s);
    if (n>800) {
        s+=n-800;
        while (((unsigned char)*s & 0xc0)==0x80) ++s;
    }
    strcpy(last,s);
    xSemaphoreGive(ui_mutex);
    cJSON_AddBoolToObject(out,"imuPage",imu);
    cJSON_AddBoolToObject(out,"recording",rec);
    cJSON_AddStringToObject(out,"text",last);
    if (ok) {
        double values[]={d.ax*9.80665,d.ay*9.80665,d.az*9.80665,d.gx,d.gy,d.gz};
        cJSON_AddItemToObject(out,"imu",cJSON_CreateDoubleArray(values,6));
    }
}

static void control_task(void *arg)
{
    (void)arg;
#ifdef DEMO_RADIO_KEY
    uint32_t active=0,finished=0;
    int64_t end_at=0;
    char last_result[232]={0};
#endif
    while (true) {
        voice_command_t command;
        bool have_command = xQueueReceive(command_queue, &command, pdMS_TO_TICKS(50)) == pdTRUE;
        xSemaphoreTake(ui_mutex, portMAX_DELAY);
#ifdef DEMO_RADIO_KEY
        voice_packet_t req;
        if(!have_command && xQueueReceive(remote_commands,&req,0)==pdTRUE){
            if(req.op==V_PING)respond(req.id,V_PONG,NULL);
            if(req.op==V_START && req.id && req.id!=finished){
                if(!recording && wifi_sta_connected()){
                    active=req.id;
                    end_at=esp_timer_get_time()+45000000;
                    imu_page=false;
                    have_command=true;
                    command=VOICE_CMD_START_RECORDING;
                }else respond(req.id,active==req.id?V_RECORDING:V_FAILED,NULL);
            }
            if(req.op==V_STOP && req.id==finished && finished)
                respond(finished,last_result[0]?V_DONE:V_FAILED,last_result);
            if(req.op==V_STOP && active && req.id==active)stop_requested=true;
        }
        if(active && esp_timer_get_time()>=end_at)stop_requested=true;
#endif
        bool start = have_command && command == VOICE_CMD_START_RECORDING &&
                     !recording && !imu_page && wifi_sta_connected();
        bool stop = recording && (stop_requested ||
                    (have_command && command == VOICE_CMD_STOP_RECORDING));
        if (have_command && command == VOICE_CMD_IMU_PAGE) imu_page = true;
        if (have_command && command == VOICE_CMD_HOME) imu_page = false;
        if (have_command) ESP_LOGI(TAG, "page=%s wifi=%s recording=%d",
                                    imu_page ? "IMU" : "HOME", wifi_sta_connected() ? "online" : "offline", recording);
        if (start) { if (transcript[0]) strcpy(previous, transcript); transcript[0] = 0; stop_requested = false; }
        if (stop) { recording = false; stopping = true; stop_requested = false; }
        xSemaphoreGive(ui_mutex);
        if (start) {
            esp_err_t err = asr_start(asr_text);
            xSemaphoreTake(ui_mutex, portMAX_DELAY);
            recording = err == ESP_OK;
#ifdef DEMO_RADIO_KEY
            if(active){
                respond(active,recording?V_RECORDING:V_FAILED,NULL);
                if(!recording){finished=active;active=0;last_result[0]=0;}
            }
#endif
            xSemaphoreGive(ui_mutex);
            if (err == ESP_OK) speech_sr_set_cloud_recording(true);
            else ESP_LOGE(TAG, "ASR start failed: %s", esp_err_to_name(err));
        }
        if (stop) {
            ESP_LOGI(TAG, "stop requested; ending cloud recording");
            speech_sr_set_cloud_recording(false);
            esp_err_t err = asr_stop();
            xSemaphoreTake(ui_mutex, portMAX_DELAY);
#ifdef DEMO_RADIO_KEY
            if(active){
                finished=active;
                active=0;
                last_result[0]=0;
                if(err==ESP_OK && strlen(transcript)<sizeof(last_result))strcpy(last_result,transcript);
                respond(finished,last_result[0]?V_DONE:V_FAILED,last_result);
            }
#endif
            stopping = false;
            xSemaphoreGive(ui_mutex);
            ESP_LOGI(TAG, "ASR stop completed: %s", esp_err_to_name(err));
        }
    }
}

static void imu_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(20);
    unsigned long sequence = 0;
    for (;;) {
        mpu6050_data_t sample = {0};
        mpu6050_raw_data_t raw;
        bool valid = mpu6050_read(&sample, &raw) == ESP_OK;
        int64_t sample_us = esp_timer_get_time();
        if (valid) send_head(&raw, sample_us);
        long long stamp = sample_us / 1000;
        xSemaphoreTake(ui_mutex, portMAX_DELAY);
        latest = sample;
        imu_ok = valid;
        xSemaphoreGive(ui_mutex);
        if (valid) {
            printf("[GLASS]%lld,%lu,%d,%d,%d,%d,%d,%d\n", stamp, sequence,
                   raw.ax, raw.ay, raw.az, raw.gx, raw.gy, raw.gz);
            fflush(stdout);
        }
        ++sequence;
        if (xTaskGetTickCount() - wake >= period) wake = xTaskGetTickCount();
        vTaskDelayUntil(&wake, period);
    }
}

static void ui(void)
{
    static char text[sizeof(transcript)];
    xSemaphoreTake(ui_mutex, portMAX_DELAY);
    mpu6050_data_t d = latest;
    bool valid = imu_ok;
    bool imu = imu_page, rec = recording, closing = stopping;
    memcpy(text, transcript, sizeof(text));
    xSemaphoreGive(ui_mutex);
    oled_clear();
    if (imu) {

        oled_text(0, 0, "IMU DATA");
        if (valid) {
            char b[24];
            snprintf(b, sizeof(b), "AX %.2f AY %.2f", d.ax, d.ay); oled_text(2, 0, b);
            snprintf(b, sizeof(b), "AZ %.2f GX %.1f", d.az, d.gx); oled_text(3, 0, b);
            snprintf(b, sizeof(b), "GY %.1f GZ %.1f", d.gy, d.gz); oled_text(4, 0, b);
        } else oled_text(2, 0, "IMU UNAVAILABLE");
    } else {
        const char *status = closing ? "STOPPING..." : rec ?
            "\xE5\xBC\x80\xE5\xA7\x8B\xE9\x87\x87\xE9\x9B\x86\xE9\x9F\xB3\xE9\xA2\x91..." :
            wifi_sta_connected() ?
            "\xE5\xB7\xB2\xE8\xBF\x9E\xE6\x8E\xA5\xEF\xBC\x8C\xE7\xAD\x89\xE5\xBE\x85\xE9\x87\x87\xE9\x9B\x86" :
            "\xE6\xAD\xA3\xE5\x9C\xA8\xE8\xBF\x9E\xE6\x8E\xA5WiFi...";
        oled_utf8_text(0, 0, rec ? "Recording..." : (!closing && wifi_sta_connected()) ? "Wi-Fi OK" : status);
        /* Page 2 is the second 16-pixel text row. */
        oled_utf8_block(2, text);
    }
    int pct=glass_percent();
    char bat[8]="--%";
    if (pct>=0 && pct<=100) snprintf(bat,sizeof bat,"%d%%",pct);
    oled_text(0,17,bat);
    oled_flush();
}

void app_main(void)
{
    ESP_LOGI(TAG, "boot: reset reason %d", (int)esp_reset_reason());
    ui_mutex = xSemaphoreCreateMutex();
#ifdef DEMO_RADIO_KEY
    remote_commands=xQueueCreate(5,sizeof(voice_packet_t));
    ESP_ERROR_CHECK(remote_commands ? ESP_OK : ESP_ERR_NO_MEM);
#endif
    command_queue = xQueueCreate(8, sizeof(voice_command_t));
    ESP_ERROR_CHECK(ui_mutex && command_queue ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(bsp_init());
    esp_err_t oled_err = oled_init();
    if (oled_err != ESP_OK)
        ESP_LOGW(TAG, "OLED unavailable; continuing without display: %s", esp_err_to_name(oled_err));
    ESP_ERROR_CHECK(xTaskCreate(imu_task, "imu50", 4096, NULL, 6, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(ics43434_init());
    ESP_ERROR_CHECK(wifi_sta_start());
    ESP_ERROR_CHECK(xTaskCreate(control_task, "voice_control", 8192, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    glass_io_init();
    ESP_ERROR_CHECK(speech_sr_start(voice_command));
    ESP_LOGI(TAG, "ready; say the wake word, then a command");
    while (true) { ui(); vTaskDelay(pdMS_TO_TICKS(100)); }
}

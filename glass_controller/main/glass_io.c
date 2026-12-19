#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"
#include "nvs.h"
#include "lwip/sockets.h"
#include "cJSON.h"
#include <stdatomic.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_sta_asr_api.h"
#include "glass_io.h"

static nvs_handle_t prefs;
static atomic_int battery = -1;
static atomic_int voltage;
static atomic_int mapping;
static atomic_bool pair_request;
static atomic_bool approved;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cal;

int glass_percent(void) { return battery; }

// Approximate single-cell Li-ion curve. ADC1 CH0 = GPIO1, equal 100k divider.
static void sample(void)
{
    static const int mv[] = {3300,3550,3650,3700,3740,3780,3830,3900,3980,4090,4200};
    int sum = 0, raw, pin;
    for (int i=0; i<32; ++i) {
        if (adc_oneshot_read(adc, ADC_CHANNEL_0, &raw) != ESP_OK) {
            battery = -1; voltage = 0; return;
        }
        sum += raw;
    }
    if (adc_cali_raw_to_voltage(cal, sum/32, &pin) != ESP_OK) {
        battery = -1; voltage = 0; return;
    }
    int v = pin * 2;
    voltage = v;
    int pct = -1;
    if (v >= 2700 && v <= 4250) {
        pct = 0;
        for (int i=1; i<=10; ++i) {
            if (v >= mv[i]) pct = i*10;
            else if (v >= mv[i-1]) pct += (v-mv[i-1])*10/(mv[i]-mv[i-1]);
        }
    }
    battery = pct;
    ESP_LOGI("GLASS_IO","VBAT=%dmV estimate=%d%% IO7=%d",v,pct,gpio_get_level(7));
}

static void keys(void *arg)
{
    int stable=1, count=0;
    int64_t down=0, next=0;
    bool confirming=false;
    while (true) {
        int64_t now=esp_timer_get_time();
        int level=gpio_get_level(7);
        if (level==stable) count=0;
        else if (++count>=3) {
            count=0; stable=level;
            if (!level) { down=now; confirming=pair_request; }
            else if (down) {
                int action=now-down>=800000 ? 1 : atomic_load(&mapping);
                ESP_LOGI("GLASS_IO","IO7 action=%d",action);
                glass_key_action(action);
                down=0;
            }
        }
        if (down && confirming && now-down>=2500000 && pair_request) {
            approved=true; down=0;
            ESP_LOGI("GLASS_IO","IO7 pairing confirmed");
        }
        if (cal && now>=next) { sample(); next=now+5000000; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void reply(int fd, struct sockaddr_in *peer, cJSON *obj)
{
    char buf[1450];
    if (!cJSON_PrintPreallocated(obj,buf,sizeof buf,false)) {
        cJSON_ReplaceItemInObject(obj,"text",cJSON_CreateString("…"));
    }
    if (cJSON_PrintPreallocated(obj,buf,sizeof buf,false))
        sendto(fd,buf,strlen(buf),0,(struct sockaddr *)peer,sizeof *peer);
    cJSON_Delete(obj);
}

// Only discovery is broadcast. State is returned to the paired client by unicast.
static void link_task(void *arg)
{
    char owner[33]={0}, candidate[33]={0};
    size_t len=sizeof owner;
    if (nvs_get_str(prefs,"owner",owner,&len)!=ESP_OK) owner[0]=0;
    int64_t until=0;
    struct sockaddr_in local={.sin_family=AF_INET,.sin_port=htons(48152)};
    int fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if (fd<0 || bind(fd,(struct sockaddr *)&local,sizeof local)<0) {
        ESP_LOGE("GLASS_IO","UDP bind failed");
        if (fd>=0) close(fd);
        vTaskDelete(NULL); return;
    }
    struct timeval timeout={.tv_usec=250000};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout);
    for (;;) {
        struct sockaddr_in peer;
        socklen_t size=sizeof peer;
        char req[64];
        int n=recvfrom(fd,req,sizeof(req)-1,0,(struct sockaddr *)&peer,&size);
        int64_t now=esp_timer_get_time();
        if (now>=until) { candidate[0]=0; pair_request=false; approved=false; }
        if (pair_request && atomic_exchange(&approved,false)) {
            if (nvs_set_str(prefs,"owner",candidate)==ESP_OK && nvs_commit(prefs)==ESP_OK)
                strcpy(owner,candidate);
            pair_request=false; candidate[0]=0;
        }
        if (n<0) continue;
        req[n]=0;
        if (!strcmp(req,"glass1?")) {
            sendto(fd,"glass1!",7,0,(struct sockaddr *)&peer,size); continue;
        }
        if (n!=41 || strncmp(req,"glass1:",7) || req[39]!=':' ||
            strspn(req+7,"0123456789abcdef")!=32) continue;
        req[39]=0;
        char *id=req+7;
        char op=req[40];
        if (strcmp(id,owner)) {
            if (op=='P' && !candidate[0]) {
                strcpy(candidate,id); until=now+15000000; pair_request=true;
            }
            sendto(fd,"glass1-lock",11,0,(struct sockaddr *)&peer,size);
            continue;
        }
        if (op>='0' && op<='3' && mapping!=op-'0' &&
            nvs_set_u8(prefs,"key",op-'0')==ESP_OK && nvs_commit(prefs)==ESP_OK)
            mapping=op-'0';
        cJSON *out=cJSON_CreateObject();
        if (!out) continue;
        cJSON_AddNumberToObject(out,"glass",1);
        cJSON_AddNumberToObject(out,"mv",voltage);
        cJSON_AddNumberToObject(out,"battery",battery);
        cJSON_AddNumberToObject(out,"key",mapping);
        glass_snapshot(out);
        reply(fd,&peer,out);
    }
}

void glass_io_init(void)
{
    ESP_ERROR_CHECK(nvs_open("glass_io",NVS_READWRITE,&prefs));
    uint8_t mode;
    if (nvs_get_u8(prefs,"key",&mode)==ESP_OK && mode<4) mapping=mode;
    gpio_config_t key={.pin_bit_mask=1ULL<<7,.mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&key));
    adc_oneshot_unit_init_cfg_t unit={.unit_id=ADC_UNIT_1};
    adc_oneshot_chan_cfg_t ch={.atten=ADC_ATTEN_DB_12,.bitwidth=ADC_BITWIDTH_DEFAULT};
    adc_cali_curve_fitting_config_t cfg={.unit_id=ADC_UNIT_1,.chan=ADC_CHANNEL_0,
        .atten=ADC_ATTEN_DB_12,.bitwidth=ADC_BITWIDTH_DEFAULT};
    if (adc_oneshot_new_unit(&unit,&adc)!=ESP_OK ||
        adc_oneshot_config_channel(adc,ADC_CHANNEL_0,&ch)!=ESP_OK ||
        adc_cali_create_scheme_curve_fitting(&cfg,&cal)!=ESP_OK)
        ESP_LOGW("GLASS_IO","ADC calibration unavailable");
    ESP_ERROR_CHECK(xTaskCreate(keys,"keys",4096,NULL,4,NULL)==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(link_task,"glass_link",8192,NULL,3,NULL)==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

#include "ICS43434.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include <stdlib.h>
#include <inttypes.h>
static i2s_chan_handle_t rx;
/* Capture both slots for wiring diagnostics; ASR still receives only left PCM. */
static int32_t raw_buffer[640 * 2];
esp_err_t ics43434_init(void){
    /* ICS-43434 uses standard I2S with 24-bit samples in 32-bit slots. */
    i2s_chan_config_t cc=I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0,I2S_ROLE_MASTER);
    cc.dma_desc_num=4;
    cc.dma_frame_num=256; /* Stereo: 256 frames * 8 bytes fits one DMA buffer. */
    ESP_ERROR_CHECK(i2s_new_channel(&cc,NULL,&rx));
    i2s_std_config_t c={.clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(16000),.slot_cfg=I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,I2S_SLOT_MODE_STEREO),.gpio_cfg={.mclk=I2S_GPIO_UNUSED,.bclk=ICS43434_SCK_IO,.ws=ICS43434_WS_IO,.dout=I2S_GPIO_UNUSED,.din=ICS43434_SD_IO}};
    c.slot_cfg.slot_mask=I2S_STD_SLOT_BOTH;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx,&c));
    ESP_LOGI("ICS43434","I2S0 Philips stereo diagnostics, ASR=left; WS=16000 Hz SCK=1024000 Hz, 32-bit slots; BCLK=%d WS=%d DIN=%d; LR must be low",ICS43434_SCK_IO,ICS43434_WS_IO,ICS43434_SD_IO);
    esp_err_t err=i2s_channel_enable(rx);
    if(err==ESP_OK) ESP_LOGI("ICS43434","I2S RX enabled; left/right diagnostics will appear during listening");
    return err;
}
void ics43434_flush(void){int32_t raw[320];size_t bytes;for(int i=0;i<4;i++)i2s_channel_read(rx,raw,sizeof(raw),&bytes,100);}
int ics43434_read(int16_t*s,size_t n,uint32_t t){
    static int report, errors;
    size_t bytes=0;
    size_t want=n>640?640:n;
    esp_err_t err=i2s_channel_read(rx,raw_buffer,want*2*sizeof(raw_buffer[0]),&bytes,t);
    if(err!=ESP_OK){
        if((++errors%10)==1) ESP_LOGW("ICS43434","I2S read failed: %s",esp_err_to_name(err));
        return 0;
    }
    size_t got=bytes/(2*sizeof(raw_buffer[0]));
    int32_t peak=0, right_peak=0;
    int32_t left_min=INT32_MAX, left_max=INT32_MIN;
    int32_t right_min=INT32_MAX, right_max=INT32_MIN;
    /* Keep the most significant 16 of the 24 valid bits for PCM_S16LE ASR. */
    for(size_t i=0;i<got;i++){
        int32_t left=raw_buffer[2*i], right=raw_buffer[2*i+1];
        s[i]=(int16_t)(left>>16);
        int32_t a=abs(s[i]), b=abs((int16_t)(right>>16));
        if(a>peak)peak=a;
        if(b>right_peak)right_peak=b;
        if(left<left_min)left_min=left;
        if(left>left_max)left_max=left;
        if(right<right_min)right_min=right;
        if(right>right_max)right_max=right;
    }
    if(got && (++report%25)==0){
        ESP_LOGI("ICS43434","samples=%u peak=%"PRId32" right_peak=%"PRId32" rawL=[%"PRId32",%"PRId32"] rawR=[%"PRId32",%"PRId32"]",
                 (unsigned)got,peak,right_peak,left_min,left_max,right_min,right_max);
        if(peak<=1 && right_peak>8)
            ESP_LOGW("ICS43434","Audio appears in RIGHT slot; check LR voltage at microphone pin and WS wiring");
    }
    return (int)got;
}

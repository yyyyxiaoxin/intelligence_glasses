#include "OLED.h"
#include "bsp.h"
#include "driver/i2c_master.h"
#include <string.h>
#include <stdbool.h>
#include "oled_ascii.h"
static i2c_master_dev_handle_t d; static uint8_t fb[128*8];
static bool oled_ready;
extern const uint8_t oled_font16_bin_start[] asm("_binary_oled_font16_bin_start");
extern const uint8_t oled_font16_bin_end[] asm("_binary_oled_font16_bin_end");
static esp_err_t cmd(uint8_t c){uint8_t b[2]={0,c};return i2c_master_transmit(d,b,2,100);}
esp_err_t oled_init(void){
    oled_ready = false;
    i2c_device_config_t c={.dev_addr_length=I2C_ADDR_BIT_LEN_7,.device_address=0x3c,.scl_speed_hz=400000};
    esp_err_t err=i2c_master_bus_add_device(bsp_oled_bus,&c,&d);
    if(err!=ESP_OK)return err;
    const uint8_t init[]={0xae,0x20,0x00,0xb0,0xc8,0x00,0x10,0x40,0x81,0x7f,0xa1,0xa6,0xa8,0x3f,0xd3,0x00,0xd5,0x80,0xd9,0xf1,0xda,0x12,0xdb,0x40,0x8d,0x14,0xaf};
    for(size_t i=0;i<sizeof(init);i++){
        err=cmd(init[i]);
        if(err!=ESP_OK){i2c_master_bus_rm_device(d);d=NULL;return err;}
    }
    oled_ready=true;
    oled_clear();
    oled_flush();
    return ESP_OK;
}
void oled_clear(void){memset(fb,0,sizeof(fb));}
static void ascii(int page, int x, unsigned char ch){
    if(page<0||page>7||x<0||x+6>128)return;
    if(ch<32||ch>126)ch='?';
    memcpy(fb+page*128+x,oled_ascii[ch-32],5);
    fb[page*128+x+5]=0;
}
void oled_text(int row,int col,const char*s){
    if(col<0||!s)return;
    while(*s&&col<21)ascii(row,col++*6,(unsigned char)*s++);
}
static uint16_t next_utf8(const char **p){const uint8_t*q=(const uint8_t*)*p;if(!*q)return 0;if(*q<0x80){(*p)++;return*q;}if((*q&0xe0)==0xc0&&q[1]){*p+=2;return((q[0]&31)<<6)|(q[1]&63);}if((*q&0xf0)==0xe0&&q[1]&&q[2]){*p+=3;return((q[0]&15)<<12)|((q[1]&63)<<6)|(q[2]&63);}(*p)++;return '?';}
static void hanzi(int x,int page,uint16_t cp){size_t n=(oled_font16_bin_end-oled_font16_bin_start)/34,lo=0,hi=n;while(lo<hi){size_t m=(lo+hi)/2;const uint8_t*e=oled_font16_bin_start+m*34;uint16_t v=e[0]|(e[1]<<8);if(v<cp)lo=m+1;else hi=m;}if(lo>=n){oled_text(page,x/6,"?");return;}const uint8_t*e=oled_font16_bin_start+lo*34;if((e[0]|(e[1]<<8))!=cp){oled_text(page,x/6,"?");return;}if(page<7&&x<=112){memcpy(fb+page*128+x,e+2,16);memcpy(fb+(page+1)*128+x,e+18,16);}}
void oled_utf8_text(int x,int page,const char*s){
    if(!s||x<0||page<0||page>6)return;
    while(*s){uint16_t cp=next_utf8(&s);int width=cp<128?6:16;
        if(x+width>128)break;
        if(cp<128)ascii(page,x,(unsigned char)cp);else hanzi(x,page,cp);
        x+=width;
    }
}
/* Wrap at glyph boundaries and scroll only the transcript area. */
void oled_utf8_block(int first_page,const char*s){
    if(!s||first_page<0||first_page>6)return;
    int page=first_page,x=0;
    while(*s){uint16_t cp=next_utf8(&s);int width=cp<128?6:16;
        if(cp=='\r')continue;
        if(cp=='\n'||x+width>128){page+=2;x=0;}
        if(page>6){
            size_t keep=(size_t)(6-first_page)*128;
            memmove(fb+first_page*128,fb+(first_page+2)*128,keep);
            memset(fb+6*128,0,256);page=6;
        }
        if(cp=='\n')continue;
        if(cp<128)ascii(page,x,(unsigned char)cp);else hanzi(x,page,cp);
        x+=width;
    }
}
void oled_flush(void){if(!oled_ready)return;for(int p=0;p<8;p++){cmd(0xb0+p);cmd(0);cmd(0x10);uint8_t b[129];b[0]=0x40;memcpy(b+1,&fb[p*128],128);i2c_master_transmit(d,b,sizeof(b),100);}}

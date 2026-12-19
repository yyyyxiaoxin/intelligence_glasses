#include "keyboard.h"
#include "XL9555.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
esp_err_t keyboard_init(void){return xl9555_init();}
int keyboard_get(void){static uint8_t old=0xff;uint8_t k=0xff;if(xl9555_read_keys(&k)!=ESP_OK)return KEY_NONE;int r=KEY_NONE;/* active low: P1.6/P1.5/P1.4 */if((old&0x40)&&!(k&0x40))r=KEY1;if((old&0x20)&&!(k&0x20))r=KEY2;if((old&0x10)&&!(k&0x10))r=KEY3;old=k;return r;}

#include "XL9555.h"
#include "bsp.h"
#include "driver/i2c_master.h"

#define XL9555_ADDR 0x20
static i2c_master_dev_handle_t dev;
static esp_err_t reg_write(uint8_t r, uint8_t v) { uint8_t b[2]={r,v}; return i2c_master_transmit(dev,b,2,100); }
static esp_err_t reg_read(uint8_t r, uint8_t *v) { return i2c_master_transmit_receive(dev,&r,1,v,1,100); }
esp_err_t xl9555_init(void) {
    i2c_device_config_t c={.dev_addr_length=I2C_ADDR_BIT_LEN_7,.device_address=XL9555_ADDR,.scl_speed_hz=400000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bsp_i2c_bus,&c,&dev));
    ESP_ERROR_CHECK(reg_write(0x06,0x0f)); /* P0.0..3 inputs */
    return reg_write(0x07,0x00); /* P1.4..6 inputs, rest outputs */
}
esp_err_t xl9555_read_keys(uint8_t *keys) {
    uint8_t p0=0,p1=0; esp_err_t e=reg_read(0x00,&p0); if(e!=ESP_OK)return e;
    e=reg_read(0x01,&p1); if(e==ESP_OK) *keys=(uint8_t)(((p1>>4)&0x07)<<4)|(p0&0x0f); return e;
}

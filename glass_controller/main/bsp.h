#pragma once
#include "driver/i2c_master.h"
#include "esp_err.h"

#define BSP_I2C_SCL 5
#define BSP_I2C_SDA 4
#define BSP_OLED_SCL 8
#define BSP_OLED_SDA 9
#define BSP_MPU_INT (-1) /* Not connected; polling only. */
#define BSP_I2C_FREQ_HZ 400000

extern i2c_master_bus_handle_t bsp_i2c_bus;
extern i2c_master_bus_handle_t bsp_oled_bus;
esp_err_t bsp_init(void);

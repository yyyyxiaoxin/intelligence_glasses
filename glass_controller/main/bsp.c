#include "bsp.h"
#include "driver/gpio.h"

i2c_master_bus_handle_t bsp_i2c_bus;
i2c_master_bus_handle_t bsp_oled_bus;

esp_err_t bsp_init(void)
{
    i2c_master_bus_config_t c = {
        .i2c_port = I2C_NUM_0, .sda_io_num = BSP_I2C_SDA, .scl_io_num = BSP_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&c, &bsp_i2c_bus));
    c.i2c_port = I2C_NUM_1; c.sda_io_num = BSP_OLED_SDA; c.scl_io_num = BSP_OLED_SCL;
    return i2c_new_master_bus(&c, &bsp_oled_bus);
}

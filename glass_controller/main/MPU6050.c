#include "MPU6050.h"
#include "bsp.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mpu6050_core.h"

#define TAG "MPU6050"
static mpu6050_handle_t devices[2], *active;
static unsigned failures, read_errors;
static int64_t retry_at, log_at;

// Called only by the UI task. Reuse both device handles across retries.
esp_err_t mpu6050_init(void)
{
    if (active) return ESP_OK;
    if (esp_timer_get_time() < retry_at) return ESP_ERR_NOT_FINISHED;
    if (failures) {
        esp_err_t reset = i2c_master_bus_reset(bsp_i2c_bus);
        if (reset != ESP_OK) ESP_LOGW(TAG, "bus reset: %s", esp_err_to_name(reset));
    }
    esp_err_t results[2];
    for (int i=0; i<2; ++i) {
        const uint8_t addr = MPU6050_DEFAULT_ADDRESS + i;
        mpu6050_handle_t *sensor = &devices[i];
        if (!sensor->device) {
            results[i] = mpu6050_create(sensor, bsp_i2c_bus, addr, BSP_I2C_FREQ_HZ);
            if (results[i] != ESP_OK) continue;
        }
        // As on the glove, read WHO_AM_I directly without a probe prerequisite.
        results[i] = mpu6050_configure(sensor, NULL);
        if (results[i] == ESP_OK) {
            active = sensor;
            ESP_LOGI(TAG, "ready addr=0x%02x WHO_AM_I=0x%02x after %u retries",
                     addr, sensor->who_am_i, failures);
            failures = read_errors = 0;
            log_at = 0;
            return ESP_OK;
        }
    }
    ++failures;
    int delay_ms = failures<4 ? 300 : failures<8 ? 1000 : 5000;
    int sda=gpio_get_level(BSP_I2C_SDA), scl=gpio_get_level(BSP_I2C_SCL);
    ESP_LOGW(TAG, "attempt=%u SDA4=%d SCL5=%d 0x68=%s 0x69=%s retry=%dms",
             failures,sda,scl,esp_err_to_name(results[0]),esp_err_to_name(results[1]),delay_ms);
    if (failures==6 && sda && scl) {
        unsigned found=0;
        for (int a=8;a<0x78;++a) {
            esp_err_t e=i2c_master_probe(bsp_i2c_bus,a,10);
            if (e==ESP_ERR_TIMEOUT) break;
            if (e==ESP_OK) { ESP_LOGI(TAG,"I2C ACK 0x%02x",a); ++found; }
        }
        ESP_LOGI(TAG,"I2C scan: %u responses",found);
    }
    retry_at = esp_timer_get_time() + delay_ms*1000;
    return results[0] == ESP_ERR_NOT_FOUND ? results[1] : results[0];
}

esp_err_t mpu6050_read(mpu6050_data_t *d)
{
    if (!d) return ESP_ERR_INVALID_ARG;
    esp_err_t err = mpu6050_init();
    if (err != ESP_OK) return err;
    mpu6050_sample_t sample;
    err = mpu6050_read_sample(active, &sample);
    if (err!=ESP_OK) {
        if (++read_errors>=3) {
            ESP_LOGW(TAG,"3 read failures: %s; probing again",esp_err_to_name(err));
            active=NULL;
            failures=1;
            retry_at=esp_timer_get_time()+300000;
        }
        return err;
    }
    read_errors=0;
    *d = (mpu6050_data_t){
        .ax = sample.accel_x_g, .ay = sample.accel_y_g, .az = sample.accel_z_g,
        .gx = sample.gyro_x_dps, .gy = sample.gyro_y_dps, .gz = sample.gyro_z_dps,
    };
    if (esp_timer_get_time()>=log_at) {
        ESP_LOGI(TAG,"accel(g) %.3f %.3f %.3f gyro(dps) %.2f %.2f %.2f",
                 d->ax,d->ay,d->az,d->gx,d->gy,d->gz);
        log_at=esp_timer_get_time()+2000000;
    }
    return ESP_OK;
}

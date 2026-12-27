#pragma once
#include "esp_err.h"
#include "mpu6050_core.h"
typedef struct { float ax, ay, az, gx, gy, gz; } mpu6050_data_t;
esp_err_t mpu6050_init(void);
esp_err_t mpu6050_read(mpu6050_data_t *d, mpu6050_raw_data_t *raw);

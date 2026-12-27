set(WEBSOCKET_COMPONENT espressif__esp_websocket_client)
idf_component_register(SRCS "glass_io.c" "blufi_init.c" "blufi_security.c" "glass_ble.c" "wifi_sta_asr_api.c" "speech_sr.c" "main.c" "bsp.c" "OLED.c" "MPU6050.c" "mpu6050_core.c" "ICS43434.c"
                    INCLUDE_DIRS "."
                    EMBED_FILES "oled_font16.bin"
                    REQUIRES esp_timer esp_adc lwip bt driver esp_wifi esp_event esp_netif nvs_flash ${WEBSOCKET_COMPONENT} esp-sr mbedtls json esp-tls)

# 眼镜演示版

配合手套 main 使用。将 main/project_secrets.h.example 复制为 main/project_secrets.h，填写讯飞中英文实时语音转写大模型凭据，并配置 DEMO_LEFT_MAC 为左手 Wi-Fi STA 地址。将与左手相同的 16 字节随机密钥以 C 数组初始化器定义为 DEMO_RADIO_KEY，私有文件不入库。启用此功能时应同时更新眼镜与左手。

眼镜和双手连接同一热点。左手 GPIO6 切到中英翻译，GPIO4 开始，等待眼镜进入录音再说话，再按 GPIO4 结束。眼镜只收音和显示，左手负责播报。每次使用短句，转写文本上限 231 个 UTF-8 字节。遥控录音最长约 45 秒。未收到停止指令时也会自动结束。

使用 ESP-IDF 5.5.5、ESP32-S3，新建构建目录以载入 sdkconfig.defaults。已有 sdkconfig 需开启 CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC，使用 PSRAM 处理 TLS 内存需求。采集请使用 collection 分支。

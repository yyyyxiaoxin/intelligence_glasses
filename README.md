本分支使用 [glass_controller](glass_controller/) 独立工程。演示版。将左手 Wi-Fi STA 地址按六个十六进制字节填入 main/project_secrets.h 的 DEMO_LEFT_MAC。零地址关闭转发。连接与手套相同的热点后，以 50 Hz 通过 ESP-NOW 向左手发送六轴原始计数。使用 GHD1 接口及新增 20 词模型时可参与推理。

# 智能眼镜固件 v2.1

当前实测的 [glass_controller 1 眼镜控制器](glass_controller/README.md) 位于独立子目录，支持一次唤醒、四个命令词、蓝牙配网及手机状态查看。请进入该目录构建。以下为根目录 v2.1 工程说明。

主固件面向 ESP32-S3，集成 OLED 显示、MPU6050 采样、普通话语音转写和星火文字问答。请在仓库根目录编译主固件。

## v2.1 已实现的功能

| 功能 | 实现 |
| --- | --- |
| 麦克风采集 | INMP441 通过 I²S 采集 16 kHz 单声道音频。固件检测音量并自动触发一次录音，无需说固定唤醒词。 |
| 语音转写 | 通过讯飞语音听写识别普通话。识别结果在 OLED 上分页显示，同时以 UTF-8 文本输出到 UART1。 |
| 星火问答 | 问答模式下，把识别到的问题发给讯飞星火，回答以文字显示在 OLED 上。 |
| 小智设备绑定 | 联网并校时后查询设备绑定状态。首次绑定时，OLED 显示激活码，绑定完成后切换到语音结果界面。 |
| 传感器和状态 | 通过 MPU6050 采集三轴加速度、三轴角速度和温度，定期输出到 USB 监视日志。OLED 显示麦克风、绑定和语音处理状态。 |

## 硬件接线

| 模块 | ESP32-S3 接线 | 说明 |
| --- | --- | --- |
| SSD1306 OLED（128×64） | SDA → GPIO8，SCL → GPIO9 | I²C0，地址自动探测 `0x3C` / `0x3D`。 |
| MPU6050 | SDA → GPIO4，SCL → GPIO5 | I²C1，地址自动探测 `0x68` / `0x69`。 |
| INMP441 | SCK → GPIO2，WS → GPIO15，SD → GPIO16，L/R → GND | VDD 接 3.3 V，选择左声道。 |
| 外部串口接收器（可选） | RX → GPIO17，GND 共地 | UART1，115200 baud，8N1。每条原始识别文本以 CRLF 结尾。 |

各模块与 ESP32-S3 共地。主固件启动时要求 OLED 和 MPU6050 能被探测到。

## 配置与烧录

使用 ESP-IDF 5.5.5 的 ESP32-S3 开发环境。打开 ESP-IDF 终端并切换到仓库根目录。

1. 将 [wifi.example.h](ESP32_I2S_test-main/main/wifi.example.h) 复制为同目录下的 `wifi.h`，填写 2.4 GHz Wi-Fi 的 `WIFI_SSID` 和 `WIFI_PASSWORD`。
2. 开通讯飞语音听写 WebAPI。在 `ESP32_I2S_test-main/main/xfyun_iat_local.h` 中填写应用凭据。

   ```c
   #pragma once
   #define XFYUN_APPID "YOUR_IAT_APP_ID"
   #define XFYUN_API_KEY "YOUR_IAT_API_KEY"
   #define XFYUN_API_SECRET "YOUR_IAT_API_SECRET"
   ```

3. 如需问答功能，在 `main/xfyun_spark_local.h` 中填写星火 WebSocket 接口的凭据和模型参数。HOST 填域名，PATH 以 `/` 开头，DOMAIN 使用控制台给出的模型值。

   ```c
   #pragma once
   #define XFYUN_SPARK_APPID "YOUR_SPARK_APP_ID"
   #define XFYUN_SPARK_API_KEY "YOUR_SPARK_API_KEY"
   #define XFYUN_SPARK_API_SECRET "YOUR_SPARK_API_SECRET"
   #define XFYUN_SPARK_HOST "YOUR_SPARK_HOST"
   #define XFYUN_SPARK_PATH "/YOUR_SPARK_PATH"
   #define XFYUN_SPARK_DOMAIN "YOUR_SPARK_DOMAIN"
   ```

   这些本地配置文件已列入 `.gitignore`。

4. 编译并烧录。将 `COM3` 换成开发板的实际串口，例如 Linux 下的 `/dev/ttyACM0`。

   ```sh
   idf.py set-target esp32s3
   idf.py build
   idf.py -p COM3 flash monitor
   ```

## 眼镜控制器的四个命令词（glasses_test_26_9_27）

每次上电或重启后，先说一次 **Hi ESP**（嗨，E、S、P）。唤醒后可直接说以下命令。即使间隔超过 6 秒，也不用再次唤醒。

| 编号 | 命令词 | 作用 |
| --- | --- | --- |
| 1 | **查看姿态** | 切换到姿态页，查看 IMU 数据。 |
| 2 | **返回主页** | 从姿态页回到主页。 |
| 3 | **开始录音** | 在主页且 Wi-Fi 已联网时，开始向讯飞发送音频并实时转写。 |
| 4 | **停止录音** | 结束本次转写，停止发送音频。 |

唤醒和命令识别可离线使用。未接 OLED 时，可通过 USB 串口（115200 波特率）查看 `MultiNet command=1` 等日志，数字对应上表编号。

以上四条命令适用于眼镜控制器固件。编译本仓库根目录的 v2.1 固件时，请使用下方的模式切换命令。

## v2.1 操作与命令词

1. 上电后，等待设备连接 Wi-Fi 并完成网络校时。首次使用时，登录小智平台，在设备管理中输入 OLED 或 USB 日志给出的激活码。OLED 显示 `XZ OK` 后可以查看语音结果。[小智平台](https://xiaozhi.me/)
2. 默认进入转写模式。等到 `STT LISTENING` 后靠近麦克风说话，音量达到阈值会触发录音。看到 `STT SPEAK NOW` 时继续说完整的话，每轮录音约 5 秒。
3. 单独说出下表中的命令词，等待 OLED 显示切换结果和下一轮监听状态，然后再说要转写的话或要问的问题。

| 说出 | 效果 |
| --- | --- |
| **问答模式** | 切换到问答。下一轮识别到的问题会提交给星火，OLED 显示文字回答。 |
| **转写模式** | 切换回语音转写，OLED 显示识别出的原文。 |
| **文字模式** | 与「转写模式」相同。 |

固件通过匹配识别结果中是否包含命令词来切换模式。UART1 在两种模式下均输出原始识别文本，星火回答在 OLED 上查看。

| 状态 | 排查 |
| --- | --- |
| `MIC NO SIGNAL` / `MIC READ ERROR` | 检查 INMP441 供电、共地、L/R 和 I²S 接线。 |
| `STT WIFI FAIL` / `STT TIME FAIL` | 检查 Wi-Fi 配置以及网络能否访问 SNTP 服务。 |
| `STT ERROR SEE USB` | 查看 USB 日志，检查语音听写凭据、服务开通状态和网络。 |
| `QA CONFIG MISSING` / `QA ERROR SEE USB` | 检查星火本地配置、接口权限和 USB 日志。 |

## 工程目录

- `main/` 存放智能眼镜主固件，包括 OLED、麦克风、星火问答和小智绑定。
- `ESP32_I2S_test-main/` 存放独立语音测试工程，主固件复用其中的 Wi-Fi、SNTP 和讯飞语音听写模块。
- `Oled/` 存放独立 OLED 示例。
- `tools/` 存放 OLED 字库生成脚本。
- `xiaozhi-esp32-main/` 存放独立的小智上游工程源码。根目录固件的构建入口为本仓库的 `CMakeLists.txt`。

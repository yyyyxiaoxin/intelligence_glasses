演示版。将左手 Wi-Fi STA 地址按六个十六进制字节填入 main/project_secrets.h 的 DEMO_LEFT_MAC。零地址关闭转发。连接与手套相同的热点后，以 50 Hz 通过 ESP-NOW 向左手发送六轴原始计数。使用 GHD1 接口及新增 20 词模型时可参与推理。

# glass_controller 1

ESP32-S3（8 MB Flash、8 MB OPI PSRAM），ESP-IDF 5.5.5。此目录为独立的眼镜工程，可不接显示屏使用。

## 构建

在本目录复制 `main/project_secrets.h.example` 为 `main/project_secrets.h`，填写本地热点及讯飞实时转写配置。不要提交该文件。首次在 ESP-IDF PowerShell 终端执行以下命令，先下载依赖，再把四条指令写入 ESP-SR 模型词表。

```powershell
idf.py set-target esp32s3
Copy-Item commands_cn.txt managed_components/espressif__esp-sr/model/multinet_model/fst/commands_cn.txt -Force
idf.py build
idf.py -p COM25 flash monitor
```

请替换实际串口。更新或重新下载 ESP-SR 组件后，请再次复制词表并清理旧模型构建产物后编译。首次烧录需包含分区表和语音模型。

## 设备

- I²S 麦克风使用 GPIO2、15、16。OLED 使用 GPIO8、9，MPU6050 使用 GPIO4、5。IMU 无应答时会定期重新探测 0x68 和 0x69。
- GPIO1 接 1:1 电阻分压，电量按单节锂电池估算。GPIO7 低电平有效，默认短按切换转写，长按切页。
- 上电 3 分钟内可通过 BLUFI-Glass 配网。在同一可信局域网打开手机设备页，选择绑定并长按 GPIO7 约 3 秒。UDP 48152 状态传输未加密。

## 眼镜控制器的四个命令词（glasses_test_26_9_27）

每次上电或重启后，先说一次 **Hi ESP**（嗨，E、S、P）。唤醒后可直接说以下命令。即使间隔超过 6 秒，也不用再次唤醒。

| 编号 | 命令词 | 作用 |
| --- | --- | --- |
| 1 | **查看姿态** | 切换到姿态页，查看 IMU 数据。 |
| 2 | **返回主页** | 从姿态页回到主页。 |
| 3 | **开始录音** | 在主页且 Wi-Fi 已联网时，开始向讯飞发送音频并实时转写。 |
| 4 | **停止录音** | 结束本次转写，停止发送音频。 |

唤醒和命令识别可离线使用。未接 OLED 时，可通过 USB 串口（115200 波特率）查看 `MultiNet command=1` 等日志，数字对应上表编号。

"""Live USB Serial/JTAG viewer for glasses_test_26_9_27. No audio or logs saved."""
import argparse
import re
import time

import serial


def monitor(port, seconds):
    labels = {"1": "查看姿态", "2": "返回主页", "3": "开始录音", "4": "停止录音"}
    with serial.Serial(None, 115200, timeout=0.5) as usb:
        usb.port = port
        usb.dtr = usb.rts = False
        usb.open()
        print(f"{port}  115200   Hi ESP → 查看姿态 / 返回主页 / 开始录音 / 停止录音")
        print("上电只需唤醒一次。主页联网后才可开始录音，音频将发往讯飞。Ctrl+C 退出。")
        start = time.monotonic()
        last_peak = 0
        while not seconds or time.monotonic() - start < seconds:
            line = usb.readline().decode("utf-8", "replace").strip()
            line = re.sub(r"\x1b\[[0-9;]*m", "", line)
            line = line.replace("estimate=-1%", "电量待核对")
            cmd = re.search(r"MultiNet command=(\d+)", line)
            peak = re.search(r"peak=(\d+) right_peak=(\d+)", line)
            if "wake word detected" in line:
                print("[已唤醒] 可连续说命令，重启后需再次唤醒")
            elif cmd:
                print("[命令]", labels.get(cmd[1], "未知"), line)
            elif peak:
                if time.monotonic() - last_peak > 3:
                    print(f"[麦克风] 左声道 {peak[1]}  右声道 {peak[2]}")
                    last_peak = time.monotonic()
            elif "sta ip:" in line:
                print("[Wi-Fi] 已获得 IP")
            elif "RTASR session started" in line:
                print("[讯飞] 已开始转写，请说话")
            elif re.search(r"MPU6050|GLASS_IO|GLASS_BLE|command listen|recognized text|final ASR text|GLASSES:|MultiNet|WakeNet|I2S read failed|ASR stop|server error|waiting for download|panic|abort|rst:|^E \(", line):
                print(line)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("port", nargs="?", default="COM25")
    parser.add_argument("--seconds", type=int, default=0)
    args = parser.parse_args()
    try:
        monitor(args.port, args.seconds)
    except KeyboardInterrupt:
        pass
    except serial.SerialException as exc:
        raise SystemExit(f"串口不可用，请检查连接并关闭其他串口窗口。{exc}")

# 板端

验证板为图纸所示的 mPython V3（ESP32-S3）。使用 Espressif ESP Board Manager 0.5.15。板级配置集中在 boards/mpython_v3。在已导出 ESP-IDF v6.1.1 环境的 PowerShell 中运行：

```powershell
cd firmware
idf.py --version
idf.py -B build/bootstrap -D SDKCONFIG=build/bootstrap/sdkconfig reconfigure
$env:IDF_EXTRA_ACTIONS_PATH = (Resolve-Path managed_components/espressif__esp_board_manager).Path
$env:PYTHONUTF8 = "1"
idf.py bmgr -b mpython_v3 -c boards
idf.py build
```

控制台使用 USB Serial/JTAG（D− GPIO19，D+ GPIO20）。启动后通过共享串口读取 `board_audio` 日志。固件通过 Board Manager 初始化 YAML 中声明的 audio_adc 和关联的 I²C、I²S 外设。

| 信号 | GPIO |
| --- | --- |
| I²C SCL / SDA | 43 / 44，板载 4.7 kΩ 上拉 |
| I²S MCLK / BCK / LRCK | 39 / 41 / 42 |
| I²S RX / TX（主控视角） | 40 / 38 |
| A / B 键（低有效） | 0 / 46 |
| P / Y / T / H / O / N 触摸键 | 9 / 10 / 11 / 12 / 13 / 14（电容触摸通道） |
| QMI8658 INT1 | 45 |

QMI8658 与 ES8388 共用板载 I²C 总线。官方 mPython 固件使用七位地址 `0x6B` 访问 QMI8658。触摸键可通过 ESP32-S3 的电容触摸控制器读取。参考[掌控板 3.0 引脚表](https://mpython-esp32s3-doc.readthedocs.io/zh-cn/latest/1_hardware/1_3_IO.html)和[官方板级代码](https://github.com/labplus-cn/mpython_esp32s3/blob/master/port/boards/mpython_pro/modules/mpython.py)。

以音频原理图为板级依据。U7 为 ES8388，CE 接地，采用七位 I²C 地址 0x10。MIC1 接 LIN1/LIN2，MIC2 接 RIN1/RIN2。GPIO6 是声音触发电路输出，录音数据由 GPIO40 接收。

后续录音验收保留三秒 WAV、头部校验和 Windows 播放。A/B 键可供交互，指针可基于 QMI8658A 验证。

## 阶段 1 录音

固件启动后等待两秒，再采集三秒音频。录音参数为 16 kHz、16 位 PCM、双声道，保留两个麦克风通道。采集成功后通过 USB Serial/JTAG 发送十六进制 WAV，以 WAV_BEGIN 和 WAV_END 标记边界。用原始文本模式保存完整串口输出后，在 firmware 目录运行：

    python export_wav.py capture.log sample.wav --play

脚本检查 WAV 文件头、样本数和文件长度，报告各通道的峰值、RMS 和削波样本数。省略 --play 可仅导出并检查。

## 阶段 2 BLE 鼠标验证

完成上面的 Board Manager 初始化后，在 `firmware` 目录用独立的构建目录和配置编译测试固件：

```powershell
idf.py -B build/hid-test -D VOICE_MOUSE_HID_TEST=ON -D VOICE_MOUSE_REMOTE=OFF -D SDKCONFIG=build/hid-test/sdkconfig build
```

测试固件烧录后，在 Windows 的蓝牙设置中配对 `ESP32-S3 Mouse`。每按一次板上的 B 键，依次验证指针移动、左键、右键、拖动和上下滚动。分别将光标放在适合当前动作的位置。串口的 `mouse_test` 日志标记每次发送的动作。

关闭再开启 Windows 蓝牙，确认设备能重新连接，首次按 B 键从指针移动重新开始。也可在拖动中断开连接，检查重连后没有卡键。报告描述符改动后，先在 Windows 移除设备，再重新配对。

## 蓝牙遥控器模式

在 `firmware` 目录用独立配置构建：

```powershell
idf.py -B build/remote -D VOICE_MOUSE_REMOTE=ON -D VOICE_MOUSE_HID_TEST=OFF -D SDKCONFIG=build/remote/sdkconfig build
```

启动时平放板子并松开按键，等待陀螺仪和触摸键校准。Windows 蓝牙设置中的设备名为 `mPython Remote`。如果 Windows 已配对同一块板上的旧鼠标固件，先移除旧设备，再配对，以便 Windows 重新读取五键鼠标报告描述符。

| 操作 | 功能 |
| --- | --- |
| 转动板子 | 用空鼠移动指针 |
| B | 按住录音，松开停止 |
| A | 左键确认，按住 A 并移动指针可拖动 |
| Y / O | 向上 / 向下滚动，长按连续滚动 |

空鼠使用固定轴映射：绕 IMU X 轴转动控制左右，绕 Y 轴转动控制上下。Z 轴角速度和三轴加速度用于静止判定，静止时更新陀螺仪零偏。断线重连时已经按住的键需松开后再按。串口的 `remote_input` 日志可检查 IMU 识别、触摸基线和陀螺仪校准。

语音通过同一 BLE 连接的自定义 GATT 服务发送。板端以 16 kHz 采样，取左麦克风，每 20 ms 编码一个带独立预测状态的 IMA ADPCM 帧。每个通知 170 字节，应用层流量约 8.5 kB/s，比 16 位单声道 PCM 的 32 kB/s 少约 73%。每帧有会话号和序号，接收端可补静音并继续解码。发送端在 BLE 队列空间不足时丢弃当前音频帧，为 HID 留出空间。当前协议要求 ATT MTU 至少 173。参见 [Windows 接收端](../windows/README.md)。

每次启动录音时，板端先用 100 ms 音频预热高通滤波器，随后将滤波后的语音放大 6 倍，再做 ADPCM 压缩。按 B 后略停一下再开始说话。

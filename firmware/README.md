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
| QMI8658A INT1 | 45 |

以音频原理图为板级依据。U7 为 ES8388，CE 接地，采用七位 I²C 地址 0x10。MIC1 接 LIN1/LIN2，MIC2 接 RIN1/RIN2。GPIO6 是声音触发电路输出，录音数据由 GPIO40 接收。

后续录音验收保留三秒 WAV、头部校验和 Windows 播放。A/B 键可供交互，指针可基于 QMI8658A 验证。

## 阶段 1 录音

固件启动后等待两秒，再采集三秒音频。录音参数为 16 kHz、16 位 PCM、双声道，保留两个麦克风通道。采集成功后通过 USB Serial/JTAG 发送十六进制 WAV，以 WAV_BEGIN 和 WAV_END 标记边界。用原始文本模式保存完整串口输出后，在 firmware 目录运行：

    python export_wav.py capture.log sample.wav --play

脚本检查 WAV 文件头、样本数和文件长度，报告各通道的峰值、RMS 和削波样本数。省略 --play 可仅导出并检查。

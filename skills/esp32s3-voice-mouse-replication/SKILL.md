---
name: esp32s3-voice-mouse-replication
description: 复刻或适配 ESP32-S3 BLE 语音鼠标项目，包括固件、Windows 接收端和分阶段硬件验证。适用于 mPython V3 或兼容开发板，不适用于无关的 BLE HID 项目。
---

# ESP32-S3 语音鼠标复刻

使用此 skill 复刻本仓库完整的 ESP32-S3 语音鼠标，或将其移植到兼容的 ESP32-S3 开发板。交付前需分别验证 BLE 鼠标、按键通话音频、Windows 接收端和语音访问的音频路由。

## 选择复刻方式

- **原样复刻 mPython V3：**保留板级定义、支持的版本、协议和 Windows 应用。阅读仓库的 `README.md`、`firmware/README.md`、`windows/README.md` 和 `PLAN.md`，以其中的命令和验收记录为准。
- **移植到兼容开发板：**先取得目标板原理图或引脚图，以及音频编解码器和 IMU 的数据手册。修改源码前确认 I2C、I2S、按键、触摸通道、编解码器地址和 IMU 地址；不要猜测引脚、地址或触摸映射。
- **修改功能：**除非同时修改并验证固件和 Windows 接收端，否则保持通信协议不变。修改任一端之前阅读[实现约定](references/implementation-contract.md)。

## 交付流程

1. 检查工作区并保留用户已有修改。确认目标开发板、Windows 版本，以及是原样复刻还是移植。
2. 如需从零搭建，先按[开发环境说明](references/implementation-contract.md#开发环境搭建windows)安装并验证 ESP-IDF。配置 Board Manager，然后先构建能够验证关键功能的最小固件阶段，再构建完整遥控器固件。各模式使用独立构建目录和 `sdkconfig`；录音、HID 测试和遥控器构建不能共用产物。
3. 按依赖顺序验证：串口启动和外设、BLE HID、原始或录制音频、Windows BLE 接收端，最后是 VB-CABLE 和 Windows 语音访问。遇到失败先定位当前层的问题。
4. 烧录前确认实际串口和对该设备的操作授权。安装驱动或更改语音访问设置前，说明系统级改动；若用户尚未授权，先取得确认。
5. 源码模式接收正常后再打包 Windows 应用。除非发现兼容性需要，否则保留固定的 Python 和打包依赖版本。

## 必须保持的兼容性

- 遥控器广播名称为 `mPython Remote`；Windows 设备发现依赖此名称。
- 音频采用 16 kHz 单声道 IMA ADPCM，每帧 20 ms，通过自定义 GATT 通知传输，并与 BLE HID 共存。连接协商的 ATT MTU 至少为 173。
- BLE 拥塞时可以丢弃音频帧，以保持指针和按键响应；不要引入无限增长的音频重试或积压队列。
- B 键控制完整录音会话；A 键用于左键点击和拖动；Y、O 用于滚动。重连时必须安全重置输入状态，避免按键逻辑上卡住。

命令、协议细节、移植要点和验收证据见[实现约定](references/implementation-contract.md)。只需阅读与当前任务相关的章节。

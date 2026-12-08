# ESP32-S3 语音鼠标实现约定

本参考文档适用于包含此 skill 的仓库。若本文与代码不一致，以源码和开发板原理图为准。

## 可复现基线

已验证的目标为 mPython V3（ESP32-S3），使用 ESP-IDF **v6.1.1** 和 `espressif/esp_board_manager` **0.5.15**。固件板级配置位于 `firmware/boards/mpython_v3`，Windows 应用位于 `windows/`。

## 开发环境搭建（Windows）

1. 准备 Windows 11 x64、可传输数据的 USB 线、mPython V3 和本项目完整源码；构建工具及组件首次安装需要网络。若使用 Git 获取源码，还需安装 Git。安装位置和可用空间按安装器提示选择。
2. 从 [Espressif 官方 Windows 安装说明](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s3/get-started/windows-setup.html)下载 ESP-IDF Installation Manager（EIM）。在图形安装器中选择自定义安装，选择 **v6.1.1** 和 ESP32-S3 目标，完成工具链与依赖安装。不要用默认的最新版本替代项目验证版本。
3. 如果图形界面未列出该版本，可在 PowerShell 中进入下载的 EIM CLI 所在目录，运行 `.\eim.exe install -i v6.1.1 -t esp32s3`（以实际下载的可执行文件名为准）。不要指向已有的其他版本 ESP-IDF Git 仓库：安装器可能直接使用该仓库而忽略指定版本。遇到下载或安装失败时查看安装器日志并按官方说明排查。
4. 打开安装器创建的对应版本 **IDF PowerShell** 快捷方式，在其中运行 `idf.py --version`；确认输出为 v6.1.1。每次新开普通终端都需先通过安装器生成的环境激活脚本加载对应版本，脚本位置以安装结果和官方说明为准。`idf.py` 找不到时先检查是否进入了正确环境，版本不符时切换到 v6.1.1。
5. 连接开发板，在 Windows 设备管理器中确认实际串口；拔插设备可辅助辨认。串口被占用时先关闭占用程序。若没有串口，检查 USB 数据线、接口和设备管理器中的驱动状态。暂不烧录，先完成下面的 Board Manager 配置与构建。
6. 可选使用 VS Code 和 Espressif 的 ESP-IDF 扩展，但应在扩展中选用同一套 v6.1.1 环境；也可直接使用上述 IDF PowerShell。Windows 接收端源码运行需要 Python 和 `bleak`，实时音频另需 `sounddevice`；制作安装包还需要带 Tcl/Tk 的 Python 3.13 x64 和 NSIS，详见下方“Windows 接收端与打包”。

Board Manager 由 `firmware/main/idf_component.yml` 声明为 0.5.15；首次 `reconfigure` 会通过 ESP-IDF 组件管理器获取依赖，随后才可设置 `IDF_EXTRA_ACTIONS_PATH` 并运行 `idf.py bmgr`。若组件下载失败，检查网络和该命令的错误日志，不要手动猜测组件目录。

在已导出 ESP-IDF 环境的 PowerShell 中，首次正常构建前先生成 Board Manager 产物：

```powershell
cd firmware
idf.py -B build/bootstrap -D SDKCONFIG=build/bootstrap/sdkconfig reconfigure
$env:IDF_EXTRA_ACTIONS_PATH = (Resolve-Path managed_components/espressif__esp_board_manager).Path
$env:PYTHONUTF8 = "1"
idf.py bmgr -b mpython_v3 -c boards
```

构建模式必须相互隔离：

```powershell
# 板载音频采集检查
idf.py build

# 仅 BLE HID
idf.py -B build/hid-test -D VOICE_MOUSE_HID_TEST=ON -D VOICE_MOUSE_REMOTE=OFF -D SDKCONFIG=build/hid-test/sdkconfig build

# 完整 BLE HID + 语音遥控器
idf.py -B build/remote -D VOICE_MOUSE_REMOTE=ON -D VOICE_MOUSE_HID_TEST=OFF -D SDKCONFIG=build/remote/sdkconfig build
```

烧录时使用确认过的实际串口，例如 `idf.py -B build/remote -p COM34 flash`。不要直接沿用示例端口号。

## 板级实现要点

mPython V3 使用 I2C SCL/SDA GPIO 43/44，以及 I2S MCLK/BCK/LRCK/DIN GPIO 39/41/42/40。板载 ES8388 音频编解码器的七位 I2C 地址为 `0x10`，QMI8658 IMU 地址为 `0x6B`，IMU 标识应为 `0x05`。实体 A、B 键分别为 GPIO 0、46，低电平有效。触摸 Y/O 使用 ESP32-S3 触摸通道 10/13。

移植时同时更新 `firmware/boards/` 下的 Board Manager YAML 和 `firmware/main/remote_input.c` 中的显式映射与初始化。仅修改 YAML 不会改变应用代码中硬编码的 GPIO、I2C、触摸、IMU 或编解码器假设。确认目标音频编解码器的 I2S 方向和麦克风输入路径，不要假设它与 ES8388 一致。

验收时保留以下启动条件：

- 启动时将板子水平静置，不按住实体键或触摸键，让陀螺仪和触摸校准完成。
- 检查串口日志中的 `mPython Remote` 广播、触摸基线、IMU 识别与校准，并确认没有编解码器错误。
- BLE HID 报告描述符发生变化后，在 Windows 中移除旧蓝牙配对并重新配对，使系统刷新描述符。

## 固件与 Windows 协议约定

语音 GATT 服务 UUID 为 `55670000-8375-4ddd-9c4e-b1daab42f302`；流特征 UUID 为 `55670001-8375-4ddd-9c4e-b1daab42f302`。

- 可读取的特征值采用小端 `<BBHH>`：版本 `1`、编码 `1`（IMA ADPCM）、采样率 16000 Hz、每帧 320 个采样。
- 每个通知以小端 `<BBHH>` 开头：版本、标志、会话号、序号。标志 `2` 表示开始会话，`1` 表示结束，`0` 表示音频。
- 音频通知共 170 字节：6 字节头部、16 位有符号预测值、ADPCM 步长索引字节、保留字节，接着是 160 字节 IMA ADPCM 数据。低半字节在前。
- 每帧音频拥有独立的预测值和索引状态。接收端可以对缺失序号补静音，并继续解码后续帧。
- 固件要求 ATT MTU >= 173 才开始录音。当当前可发送的 BLE 包少于两个时，不发送音频帧，以保持 HID 响应。

修改协议时必须同步修改接收端和固件、保留明确的版本检查，并在真实配对设备上测试。不要静默接受未知格式描述。

## Windows 接收端与打包

使用源码模式接收录音时，在合适的 Windows Python 环境安装依赖，并用已配对开发板的地址运行接收端：

```powershell
python -m pip install bleak
python windows/voice_receiver.py --address <BLE_ADDRESS> --directory firmware/build/recordings
```

使用语音访问音频路由时，安装 `sounddevice`，选择名为 `CABLE Input (VB-Audio Virtual Cable)` 的 Windows WASAPI 端点，向其输出 48 kHz 双声道音频。在 Windows 语音访问中选择 `CABLE Output (VB-Audio Virtual Cable)` 作为麦克风。Windows 的普通默认播放设备保持为扬声器或耳机。

构建可分发应用需要带 Tcl/Tk 的 Python **3.13 x64** 和 NSIS。`windows/build-installer.ps1` 固定使用 PyInstaller 6.22.3、Bleak 3.1.0 和 SoundDevice 0.5.6；输出为 `firmware/build/windows-package/mPythonRemote-Setup-x64.exe`。应用仅在用户操作后下载 VB-CABLE 安装程序，验证下载哈希和 Authenticode 签名者，再以提升权限启动厂商安装程序。修改驱动安装流程时保留这些检查。

## 所需验收证据

原样复刻时报告：

1. 工具版本、开发板版本、确认的串口和完整遥控器构建命令。
2. IMU、触摸通道、音频编解码器、广播和校准已初始化的串口证据。
3. 配对设备的 HID 检查：移动、左键点击、拖动、滚动方向与连续滚动、重连，以及重连后按键不卡住。
4. 接收端证据：协商后的 MTU、会话开始与结束、收帧和丢帧数量，以及诊断模式下可播放的 WAV。
5. 语音访问证据：虚拟音频线端点、选定的麦克风、按下/按住/松开 B 键的流程，以及唤醒/睡眠或持续聆听行为。
6. 如需打包，还需验证安装程序生成，以及在 Windows 目标机上的安装、启动、设备发现和卸载。

按以下顺序排查：板端启动与外设 → BLE 广播与配对 → HID → GATT 订阅与 MTU → 接收端解码 → 音频端点 → 语音访问。这样可以避免把固件或 BLE 故障误判为语音访问问题。

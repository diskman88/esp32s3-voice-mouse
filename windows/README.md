# Windows 接收端

## Windows 11 x64 安装程序

运行 `mPythonRemote-Setup-x64.exe`，然后从开始菜单打开 **mPython Remote**。应用已包含 Python 和接收依赖。使用「蓝牙配对」添加 `mPython Remote`，应用会自动检测已配对的遥控器。只有一块时自动选中，多块时从列表选择，无需填写蓝牙地址。应用也会检测 VB-CABLE 的 WASAPI 播放端和录音端，并验证播放端支持 48 kHz 双声道。

缺少 VB-CABLE 时，在应用里点击「安装 VB-CABLE」。应用下载官方驱动并验证签名后打开驱动安装界面。按 Windows 提示授权，然后点击 **Install Driver**，安装完成后重启电脑。

在「语音访问设置」中打开语音访问，把其麦克风设为 `CABLE Output (VB-Audio Virtual Cable)`，并保持语音访问栏可见。在应用里点击「开始接收」，显示已连接后按住 B 进入聆听并录音，松开停止录音，约 2.5 秒后回到睡眠。接收器会确认麦克风状态，再按需发送快捷键。

开发者可用 Python 3.13 x64 和 NSIS 运行 `windows/build-installer.ps1`。输出位于 `firmware/build/windows-package/mPythonRemote-Setup-x64.exe`。

Windows 系统处理 BLE 鼠标。Python 接收程序通过同一设备的 GATT 通知接收压缩语音。单独运行录音模式时，每段保存为 16 kHz 单声道 WAV。语音访问模式默认只实时输出，需要文件时显式加 `--save-wav`。

在 Windows 配对 `mPython Remote` 后，从项目根目录运行：

```powershell
python -m pip install bleak
python windows/voice_receiver.py --address B8:F8:62:C9:5F:22 --directory firmware/build/recordings
```

`--address` 的示例值来自当前验证板。换板时使用新地址。出现 `Ready` 后按住 B 录音，松开 B 停止并保存，程序会报告收到的帧数、缺帧数及文件位置。若 Windows 缓存了旧版服务，可移除旧配对后重新连接。

板子重启或蓝牙短暂断开后，接收程序会自动重新连接、订阅语音，并结束断开前的录音会话。启用 WAV 保存时会保留已收到的音频。看到 `Ready` 再按住 B 开始新的录音。

如需把已解码的音频实时输出到虚拟音频线，安装 `sounddevice`，列出设备并选择虚拟音频线的播放端：

```powershell
python -m pip install sounddevice
python windows/voice_receiver.py --list-output-devices
python windows/voice_receiver.py --address B8:F8:62:C9:5F:22 --directory firmware/build/recordings --output-device 25 --output-rate 48000 --output-channels 2 --voice-access-continuous
```

在列表中选 `CABLE Input (VB-Audio Virtual Cable)` 的 Windows WASAPI 编号，将示例 `25` 换成实际编号。该端点用 48 kHz 双声道，接收端把板上的 16 kHz 单声道实时转换成该格式，诊断 WAV 仍使用原始速率的单声道。实时输出通常最多缓冲五帧，语音访问唤醒模式最多缓冲一秒以保留句首，欠载补静音。

打开 Windows「设置 → 辅助功能 → 语音 → 语音访问」，在语音访问栏的麦克风设置中选择 `CABLE Output (VB-Audio Virtual Cable)`。Windows 的默认播放设备应选扬声器或耳机，让 `CABLE Input` 专供接收程序。使用 `--voice-access-continuous` 时让语音访问保持聆听，板端音频由 B 键控制，待机时接收程序只输出静音。这个模式避免每次按键都重新切换语音访问的麦克风状态。

如需让语音访问栏随 B 键切换睡眠，可改用 `--voice-access` 并保持语音访问栏可见。接收端读取麦克风指示，只有在确认需要切换时才发送 `Alt+Shift+B`。松开 B 后留 2.5 秒处理命令，再回到睡眠。[VB-CABLE 官方驱动](https://vb-audio.com/Cable/) · [微软语音访问快捷键](https://support.microsoft.com/en-us/accessibility/windows/voice-access/get-started-with-voice-access)

## 语音帧格式 v1

流特征 UUID 为 `55670001-8375-4ddd-9c4e-b1daab42f302`。读取特征返回 `<BBHH`，依次是版本、编码 ID（1 为 IMA ADPCM）、采样率、每帧采样数。通知头也是 `<BBHH`，依次是版本、标志（0 音频，1 结束，2 开始）、会话号、帧序号。音频头后跟有符号 16 位预测值、8 位步长索引和一个保留字节，再跟 160 字节 ADPCM，低半字节在前。预测值是第一份样本。开始和结束通知只有六字节头。

# 开发、部署与联调流程

项目使用 mPython V3（ESP32-S3）制作 Windows 11 蓝牙语音遥控器。开发时先验证板上的录音和鼠标，再接入 BLE 语音、Windows「语音访问」和安装包。

## 当前交付目标

| 操作 | 预期行为 |
| --- | --- |
| 转动掌控板 | 空鼠移动指针 |
| 实体 A | 鼠标左键，按住可拖动 |
| 实体 B 按下 | 板端开始录音，Windows 接收器确认语音访问进入聆听后播放音频 |
| 实体 B 松开 | 板端停止录音，Windows 约等 2.5 秒处理尾句后退出聆听。等待期间重按 B 会取消这次睡眠 |
| 触摸 Y / O | 向上 / 向下滚动，长按连续滚动。P、T、H、N 已停用 |
| 换板 | 先在 Windows 配对新板。应用自动发现已配对的 `mPython Remote`，单台直接选中，多台用下拉框选择 |
| 部署到新电脑 | 安装一个 Windows 应用。应用检测 VB-CABLE，并提供官方驱动安装入口 |

## 1. 准备和构建板端

1. 使用 ESP-IDF v6.1.1 和 Espressif ESP Board Manager 0.5.15。按 [板端环境与引脚说明](firmware/README.md) 生成 mPython V3 的板级配置。
2. 初次适配硬件时，先用录音验证固件采集三秒 WAV，检查每个通道的采样率、时长、RMS 和削波。再用 HID 测试固件验证相对移动、点击、拖动和滚轮。
3. 在已导出 ESP-IDF 环境的 PowerShell 中，从项目根目录构建正式遥控器固件。每种模式使用独立的构建目录和 `sdkconfig`。

   ```powershell
   cd firmware
   idf.py -B build/remote -D VOICE_MOUSE_REMOTE=ON -D VOICE_MOUSE_HID_TEST=OFF -D SDKCONFIG=build/remote/sdkconfig build
   ```

4. 确认当前板子的串口后烧录。把示例端口改成当前板的实际端口。若端口由共享串口控制台占用，先确认队列空闲，再通过控制台临时释放串口，烧录后恢复连接。

   ```powershell
   idf.py -B build/remote -p COM34 flash
   ```

5. 重启时平放板子和松开各键。检查启动日志中的 `Advertising as mPython Remote`、Y（GPIO10）和 O（GPIO13）的触摸基线，以及陀螺仪校准。配对后实按 A、Y、O，确认移动、拖动和滚动方向。

## 2. 调通 BLE 语音与 Windows 接收

1. 在 Windows 配对 `mPython Remote`，先确认 HID 鼠标可以操作。Windows 通过同一 BLE 连接使用鼠标服务和语音服务。
2. 用 [Windows 接收器的录音模式](windows/README.md) 验证语音链路。接收器读取格式并订阅通知，显示 `Ready` 后按住 B 录音，松开检查 WAV 和缺帧统计。先验证录音，再测试虚拟音频线。
3. 将接收器播放输出接到 VB-CABLE 的 `CABLE Input`，再在 Windows「语音访问」里选择 `CABLE Output` 作为麦克风。执行一次从睡眠开始的完整按键测试，观察 `Recording started`、`listening confirmed`、`Recording ended` 和 `sleep confirmed`。
4. 联调时覆盖短按、长按、快速重按、蓝牙断连和接收器重启。按键失效时分别看板端会话、接收帧数、播放队列丢帧和聆听状态。实时模式默认不保存 WAV，诊断录音用 `--save-wav`。

当前语音协议为 16 kHz 单声道，使用 20 ms 的独立 IMA ADPCM 帧，音频通知为 170 字节，要求 ATT MTU 至少为 173。会话号和帧序号用于区分录音和统计缺帧。BLE 队列拥堵时丢弃当前音频帧，为 HID 留出空间。协议字段见 [语音帧格式](windows/README.md#语音帧格式-v1)。早期提议的整段 WAV 传输和 CRC 重传未纳入当前实时协议。

## 3. 打包与部署到另一台电脑

开发电脑需要 Python 3.13 x64（含 Tcl/Tk）和 NSIS。回到项目根目录，在 PowerShell 中运行：

```powershell
.\windows\build-installer.ps1
```

输出文件为 `firmware/build/windows-package/mPythonRemote-Setup-x64.exe`。交付前用安装产物验证启动、卸载、设备发现和 VB-CABLE 检测。Windows 代码有变更时重新生成安装包。仅修改触摸键映射时，重新编译并烧录固件即可。

目标电脑只需复制安装包。安装后，从开始菜单打开 **mPython Remote**，完成以下配置：

1. 在 Windows 配对遥控器。换板时在应用里选择新板，无需输入蓝牙地址。
2. 在应用中确认 VB-CABLE 就绪。缺少驱动时用「安装 VB-CABLE」，在驱动界面完成安装，再重启 Windows 并重新检测。
3. 打开 Windows「语音访问」，选用 `CABLE Output` 并保持语音访问栏可见。Windows 默认播放设备选扬声器或耳机。
4. 在应用点「开始接收」，再验证移动、点击、Y/O 滚动以及 B 键的录音和聆听。安装包已包含 Python 和接收依赖。

## 4. 按现象定位问题

| 现象 | 先检查 |
| --- | --- |
| Windows 找不到板子 | 用串口确认板子是否在广播。若重启后短暂广播、随后显示已连接，检查是否有另一台电脑自动连上。配对时先断开那台电脑 |
| 「开始接收」是灰色 | 顶部是否显示「VB-CABLE 已就绪」，以及「遥控器」下拉框是否已选中设备。修正后点「重新检测」 |
| 蓝牙鼠标可用，但按 B 无响应 | 接收器是否连接当前这块板并显示 `Ready`。换板后检查是否仍有旧接收进程指向旧板 |
| 接收器有录音日志，但没有聆听 | 检查语音访问栏是否可见、状态是否可读、麦克风是否选了 `CABLE Output`。查看是否记录到聆听确认或唤醒重试 |
| 已聆听，但字头或声音不完整 | 分别检查 BLE 缺帧和实时播放队列丢帧。必要时保存诊断 WAV，对比接收到的音频和实际播放效果 |

## 5. 验收记录

| 项目 | 当前结果 |
| --- | --- |
| 串口重启与重连 | 2026-12-08，在 Windows 11、Realtek 蓝牙和第一块 mPython V3（COM8）上，USB JTAG 连续重启 10 次，语音订阅和 HID 枚举均恢复 10/10。语音端约 4.6–4.7 秒，鼠标枚举检查约 7.8–8.1 秒，ATT MTU 为 247 |
| B 键同步 | 本机更新后连续三次确认按下进入聆听、松开后回到睡眠。首次唤醒被忽略的重试已通过模拟测试。实按仍观察到实时播放队列丢帧 |
| 换板 | 第二块 mPython V3（COM34）烧录校验通过，启动日志确认 Y/O 已初始化。切换接收器后实按两次 B，BLE 收帧零丢失，并确认退出聆听。实际 Y/O 滚动方向未记录实按验收 |
| Windows 安装包 | 本机已验证安装、卸载、启动、配对设备自动发现、VB-CABLE 检测及音频输出。另一台电脑曾报告「开始接收」灰色，尚无后续确认 |
| 诊断录音 | 用合成帧验证实时输出模式不会生成文件，诊断模式保存完整 WAV，掉线会清空播放队列 |
| 待回归 | 十分钟混用鼠标与语音、手动开关 Windows 蓝牙、板卡休眠唤醒，以及新电脑首次安装 VB-CABLE 后的完整联调 |

新增验收记录时，记下 Windows 版本、蓝牙适配器、板卡、固件和应用版本、ATT MTU、丢帧数和实际结果。

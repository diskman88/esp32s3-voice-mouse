# ESP32-S3 语音鼠标

用 ESP32-S3 采集语音，通过 BLE 传给 Windows 11 的「语音访问」，同时用 BLE HID 控制指针、点击和滚轮。

首块验证板为 mPython V3（ESP32-S3）。板端采用 ESP-IDF v6.1.1，重新实现板级管理、外设驱动和应用模块。完整的构建、烧录、打包、部署及验收步骤见 [开发与联调流程](PLAN.md)。

- [firmware/](firmware/README.md) — 板端入口与依赖
- [windows/](windows/README.md) — Windows 接收端与音频路由

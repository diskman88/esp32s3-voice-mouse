# 项目 Skill

`esp32s3-voice-mouse-replication` 将本仓库的硬件前置条件、固件构建、BLE 协议、Windows 接收端和分层验收流程封装为 Codex skill。

在包含本项目克隆的工作区中使用它。若要在 Windows 上为另一位 Codex 用户安装，复制该目录到其用户 skill 目录后新开一个会话：

```powershell
$codexSkillRoot = if ($env:CODEX_HOME) { Join-Path $env:CODEX_HOME 'skills' } else { Join-Path $env:USERPROFILE '.codex\skills' }
New-Item -ItemType Directory -Force -Path $codexSkillRoot
Copy-Item -Recurse -Force .\skills\esp32s3-voice-mouse-replication $codexSkillRoot
```

然后用 `$esp32s3-voice-mouse-replication` 开始请求，例如：`用 $esp32s3-voice-mouse-replication 为 mPython V3 复刻此项目。`

"""Windows launcher for the mPython Remote receiver."""

import asyncio
import hashlib
import os
from pathlib import Path
from queue import Empty, Queue
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Thread
import tkinter as tk
from tkinter import messagebox, ttk
from urllib.request import urlopen
from zipfile import ZipFile

DRIVER_URL = "https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack46.zip"
DRIVER_SHA256 = "bc44e8974191a5a2427d6c979e2dab08dbb09925f3f435dfa2f0ba3e45b6eb90"
DRIVER_SETUP = "VBCABLE_Setup_x64.exe"


def cable_device():
    import sounddevice as sd

    devices = sd.query_devices()
    for host in sd.query_hostapis():
        if host["name"] != "Windows WASAPI":
            continue
        endpoints = {devices[index]["name"]: index for index in host["devices"]}
        inputs = [index for name, index in endpoints.items()
                  if name.startswith("CABLE Output (VB-Audio Virtual Cable")
                  and devices[index]["max_input_channels"]]
        for name, index in endpoints.items():
            if inputs and name.startswith("CABLE Input (VB-Audio Virtual Cable"):
                sd.check_output_settings(device=index, channels=2, dtype="int16", samplerate=48000)
                return index
    return None


async def paired_remotes():
    from winrt.windows.devices.bluetooth import BluetoothLEDevice
    from winrt.windows.devices.enumeration import DeviceInformation, DeviceInformationKind

    selector = BluetoothLEDevice.get_device_selector_from_pairing_state(True)
    async with asyncio.timeout(8):
        devices = await DeviceInformation.find_all_async(
            selector, None, DeviceInformationKind.ASSOCIATION_ENDPOINT)
    return sorted({device.id for device in devices
                   if device.pairing.is_paired and device.name.casefold() == "mpython remote"})


def install_driver():
    with TemporaryDirectory(prefix="mpython-cable-") as directory:
        package = Path(directory) / "driver.zip"
        with urlopen(DRIVER_URL, timeout=40) as response:
            download = response.read(4 * 1024 * 1024)
        if hashlib.sha256(download).hexdigest() != DRIVER_SHA256:
            raise ValueError("VB-CABLE 安装包校验失败。请从 VB-Audio 官网检查最新驱动。")
        package.write_bytes(download)
        with ZipFile(package) as archive:
            archive.extractall(directory)
        setup = next(Path(directory).rglob(DRIVER_SETUP))
        command = """
            $ErrorActionPreference = 'Stop'
            $setup = $env:MPYTHON_CABLE_SETUP
            $signature = Get-AuthenticodeSignature -LiteralPath $setup
            if ($signature.Status -ne 'Valid' -or
                $signature.SignerCertificate.Subject -notmatch 'CN=BUREL VINCENT') {
                throw 'Invalid VB-Audio installer signature'
            }
            $process = Start-Process -FilePath $setup -WorkingDirectory (Split-Path $setup) -Verb RunAs -Wait -PassThru
            exit $process.ExitCode
        """
        subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", command],
                       env={**os.environ, "MPYTHON_CABLE_SETUP": str(setup)},
                       creationflags=subprocess.CREATE_NO_WINDOW, check=True)


class RemoteApp:
    def __init__(self, root):
        self.root = root
        self.process = None
        self.installing = False
        self.closing = False
        self.scanning = False
        self.remotes = []
        self.events = Queue()
        root.title("mPython 遥控器")
        root.minsize(535, 335)
        root.protocol("WM_DELETE_WINDOW", self.close)
        panel = ttk.Frame(root, padding=18)
        panel.pack(fill="both", expand=True)
        self.status = tk.StringVar()
        ttk.Label(panel, textvariable=self.status, wraplength=490).pack(anchor="w")
        links = ttk.Frame(panel)
        links.pack(fill="x", pady=8)
        ttk.Button(links, text="蓝牙配对", command=lambda: os.startfile("ms-settings:bluetooth")).pack(side="left")
        ttk.Button(links, text="语音访问设置",
                   command=lambda: os.startfile("ms-settings:easeofaccess-speech")).pack(side="left", padx=6)
        self.driver = ttk.Button(links, text="安装 VB-CABLE", command=self.install)
        self.driver.pack(side="left")
        ttk.Button(links, text="重新检测", command=self.refresh).pack(side="left", padx=6)
        ttk.Label(panel, text="配对 mPython Remote。将语音访问的麦克风选为 CABLE Output，并保持语音访问栏可见。",
                  wraplength=490).pack(anchor="w", pady=(4, 10))
        controls = ttk.Frame(panel)
        controls.pack(fill="x")
        ttk.Label(controls, text="遥控器").pack(side="left")
        self.remote = ttk.Combobox(controls, width=36, state="readonly")
        self.remote.set("正在检测已配对的遥控器…")
        self.remote.bind("<<ComboboxSelected>>", lambda _: self.update_controls())
        self.remote.pack(side="left", padx=8)
        self.toggle = ttk.Button(controls, text="开始接收", command=self.toggle_receiver)
        self.toggle.pack(side="left")
        self.log = tk.Text(panel, height=8, state="disabled", wrap="word")
        self.log.pack(fill="both", expand=True, pady=(10, 0))
        self.refresh()
        root.after(3000, self.scan_periodically)
        root.after(100, self.poll)

    def refresh(self):
        self.check()
        self.scan()

    def scan_periodically(self):
        self.scan()
        self.root.after(3000, self.scan_periodically)

    def scan(self):
        if self.scanning or self.process or self.closing:
            return
        self.scanning = True

        def work():
            try:
                remotes = asyncio.run(paired_remotes())
            except (OSError, TimeoutError):
                self.events.put(("remotes", None))
            else:
                self.events.put(("remotes", remotes))

        Thread(target=work, daemon=True).start()

    def show_remotes(self, remotes):
        self.scanning = False
        if self.process:
            return
        selection = self.remote.current()
        selected_id = self.remotes[selection] if selection >= 0 else None
        self.remotes = remotes or []
        names = ["mPython Remote"]
        if len(self.remotes) > 1:
            names = [f"mPython Remote ({device_id[-8:]})" for device_id in self.remotes]
        self.remote.config(values=names if self.remotes else [])
        if len(self.remotes) == 1:
            self.remote.current(0)
        elif selected_id in self.remotes:
            self.remote.current(self.remotes.index(selected_id))
        elif self.remotes:
            self.remote.set("请选择要使用的遥控器")
        elif remotes is None:
            self.remote.set("蓝牙暂不可用，正在重试")
        else:
            self.remote.set("未找到遥控器，请先蓝牙配对")
        self.update_controls()

    def update_controls(self):
        can_start = self.device is not None and self.remote.current() >= 0
        self.toggle.config(state="normal" if self.process or can_start else "disabled")

    def check(self):
        from sounddevice import PortAudioError

        try:
            self.device = cable_device()
            self.status.set("VB-CABLE 已就绪" if self.device is not None
                            else "未检测到 VB-CABLE 的 WASAPI 播放和录音端点")
        except PortAudioError as error:
            self.device = None
            self.status.set(f"音频端点不可用：{error}")
        self.driver.config(state="normal" if self.device is None and not self.installing else "disabled")
        self.update_controls()

    def install(self):
        if self.installing or not messagebox.askokcancel(
                "安装 VB-CABLE", "将从 VB-Audio 官网下载安装程序。请在管理员提示后点击 Install Driver，完成后重启 Windows。"):
            return
        self.installing = True
        self.driver.config(state="disabled")
        self.status.set("正在下载并启动 VB-CABLE 安装程序…")

        def work():
            try:
                install_driver()
            except Exception as error:
                self.events.put(("driver", str(error)))
            else:
                self.events.put(("driver", None))

        Thread(target=work, daemon=True).start()

    def toggle_receiver(self):
        if self.process:
            self.stop_receiver()
            return
        self.check()
        if self.device is None:
            return
        selection = self.remote.current()
        if selection < 0:
            return
        command = [sys.executable]
        if not getattr(sys, "frozen", False):
            command.append(__file__)
        command.extend(["--receiver", "--device-id", self.remotes[selection], "--output-device", str(self.device),
                        "--output-rate", "48000", "--output-channels", "2", "--voice-access"])
        try:
            self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                            stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                                            errors="replace", creationflags=subprocess.CREATE_NO_WINDOW,
                                            env={**os.environ, "PYTHONIOENCODING": "utf-8"})
        except OSError as error:
            messagebox.showerror("启动接收器失败", str(error))
            return
        self.toggle.config(text="停止接收")
        self.remote.config(state="disabled")
        self.status.set("正在连接遥控器…")
        process = self.process

        def read():
            with process.stdout:
                for line in process.stdout:
                    self.events.put(("log", line))
            self.events.put(("exit", process.wait()))

        Thread(target=read, daemon=True).start()

    def stop_receiver(self):
        if self.process and not self.process.stdin.closed:
            self.process.stdin.close()
            self.toggle.config(state="disabled")

    def poll(self):
        while True:
            try:
                kind, data = self.events.get_nowait()
            except Empty:
                break
            if kind == "driver":
                self.installing = False
                self.check()
                if data:
                    messagebox.showerror("VB-CABLE 安装失败", data)
                else:
                    messagebox.showinfo("VB-CABLE", "如果刚安装了驱动，请重启 Windows 后重新检测。")
            elif kind == "remotes":
                self.show_remotes(data)
            elif kind == "log":
                self.log.config(state="normal")
                self.log.insert("end", data)
                self.log.see("end")
                self.log.config(state="disabled")
                if data.startswith("Ready"):
                    self.status.set("已连接。按住 B 聆听，松开后结束录音。")
                elif "Reconnecting" in data:
                    self.status.set("正在重新连接遥控器…")
            elif kind == "exit":
                self.stop_receiver()
                self.process = None
                self.remote.config(state="readonly")
                self.toggle.config(text="开始接收")
                self.check()
                self.scan()
                if data:
                    self.status.set(f"接收器已退出（{data}）。请查看下方日志。")
        if self.closing and not self.process:
            self.root.destroy()
        else:
            self.root.after(100, self.poll)

    def close(self):
        if self.installing:
            messagebox.showinfo("VB-CABLE", "请先完成或取消驱动安装。")
            return
        self.closing = True
        self.stop_receiver()


if __name__ == "__main__":
    if sys.argv[1:2] == ["--receiver"]:
        from voice_receiver import main

        del sys.argv[1]
        main(stop_stream=sys.stdin)
    elif sys.argv[1:2] == ["--check-cable"]:
        print(cable_device())
    elif sys.argv[1:2] == ["--list-remotes"]:
        print(*asyncio.run(paired_remotes()), sep="\n")
    else:
        root = tk.Tk()
        RemoteApp(root)
        root.mainloop()

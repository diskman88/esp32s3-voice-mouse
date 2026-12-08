"""Synchronize the Windows Voice Access sleep toggle with a recording session."""

import asyncio
import ctypes
from ctypes import wintypes
from statistics import median
from threading import Event


def voice_access_window():
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    user32.FindWindowW.argtypes = (wintypes.LPCWSTR, wintypes.LPCWSTR)
    user32.FindWindowW.restype = wintypes.HWND
    return user32.FindWindowW(None, "语音访问") or user32.FindWindowW(None, "Voice access")


def listening_state():
    """Read the visible microphone button. Return None if its state is ambiguous."""
    window = voice_access_window()
    if not window:
        return None
    user32 = ctypes.WinDLL("user32")
    gdi32 = ctypes.WinDLL("gdi32")
    user32.SetThreadDpiAwarenessContext.argtypes = (ctypes.c_void_p,)
    user32.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
    user32.GetWindowRect.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.RECT))
    user32.WindowFromPoint.argtypes = (wintypes.POINT,)
    user32.WindowFromPoint.restype = wintypes.HWND
    user32.GetAncestor.argtypes = (wintypes.HWND, wintypes.UINT)
    user32.GetAncestor.restype = wintypes.HWND
    user32.GetDC.argtypes = (wintypes.HWND,)
    user32.GetDC.restype = wintypes.HDC
    user32.ReleaseDC.argtypes = (wintypes.HWND, wintypes.HDC)
    gdi32.GetPixel.argtypes = (wintypes.HDC, ctypes.c_int, ctypes.c_int)
    gdi32.GetPixel.restype = wintypes.DWORD
    dpi_context = user32.SetThreadDpiAwarenessContext(-4)  # Per-monitor v2
    if not dpi_context:
        return None
    try:
        rect = wintypes.RECT()
        if not user32.GetWindowRect(window, ctypes.byref(rect)):
            return None
        height = rect.bottom - rect.top
        if height < 24 or rect.right - rect.left < height * 8:
            return None
        dc = user32.GetDC(None)
        if not dc:
            return None
        try:
            samples = []
            # Sample the flat fill to either side of the mic glyph and the bar beside it.
            for row in (0.25, 0.34, 0.66, 0.75):
                y = rect.top + round(row * height)
                for column in (0.27, 0.35, 0.72, 0.78, 1.04):
                    x = rect.left + round(column * height)
                    visible = user32.WindowFromPoint(wintypes.POINT(x, y))
                    if visible != window and user32.GetAncestor(visible, 2) != window:
                        return None
                    color = gdi32.GetPixel(dc, x, y)
                    if color == 0xffffffff:
                        return None
                    samples.append(tuple((color >> shift) & 255 for shift in (0, 8, 16)))
        finally:
            user32.ReleaseDC(None, dc)
    finally:
        user32.SetThreadDpiAwarenessContext(dpi_context)

    button = [color for index, color in enumerate(samples) if index % 5 != 4]
    bar = samples[4::5]
    fill = tuple(median(channel) for channel in zip(*button))
    background = tuple(median(channel) for channel in zip(*bar))
    if sum(max(abs(value - center) for value, center in zip(color, fill)) <= 20
           for color in button) < 12:
        return None
    contrast = max(abs(value - base) for value, base in zip(fill, background))
    if contrast <= 35:
        return False
    if contrast >= 65 and max(fill) - min(fill) >= 55:
        return True
    return None


def toggle_listening():
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    if not voice_access_window():
        print("Voice Access: open the Voice Access bar first.", flush=True)
        return False

    class KeyboardInput(ctypes.Structure):
        _fields_ = [("vk", wintypes.WORD), ("scan", wintypes.WORD), ("flags", wintypes.DWORD),
                    ("time", wintypes.DWORD), ("extra", ctypes.c_size_t)]

    class MouseInput(ctypes.Structure):
        _fields_ = [("x", wintypes.LONG), ("y", wintypes.LONG), ("data", wintypes.DWORD),
                    ("flags", wintypes.DWORD), ("time", wintypes.DWORD), ("extra", ctypes.c_size_t)]

    class InputPayload(ctypes.Union):
        _fields_ = [("keyboard", KeyboardInput), ("mouse", MouseInput)]

    class Input(ctypes.Structure):
        _fields_ = [("kind", wintypes.DWORD), ("payload", InputPayload)]

    keys = (0x12, 0x10, 0x42)  # Alt, Shift, B
    events = (Input * 6)(*(Input(1, InputPayload(keyboard=KeyboardInput(key, 0, flags, 0, 0)))
                           for order, flags in ((keys, 0), (keys[::-1], 2)) for key in order))
    user32.SendInput.argtypes = (wintypes.UINT, ctypes.POINTER(Input), ctypes.c_int)
    user32.SendInput.restype = wintypes.UINT
    if user32.SendInput(len(events), events, ctypes.sizeof(Input)) != len(events):
        print("Could not send the Voice Access shortcut.", flush=True)
        return False
    return True


class VoiceAccess:
    def __init__(self, toggle=toggle_listening, read_state=listening_state):
        self.toggle = toggle
        self.read_state = read_state
        self.managed = False
        self.output_ready = Event()
        self.held = False
        self.wake_retries = 0
        self.target = None
        self.pending = None
        self.confirm_timer = self.sleep_timer = None

    def begin(self):
        if self.sleep_timer:
            self.sleep_timer.cancel()
            self.sleep_timer = None
        self.managed = True
        self.held = True
        self.wake_retries = 1
        self.target = True
        if self.pending is False and self.read_state() is True:
            # A new press can use the still-active microphone while sleep is pending.
            self.output_ready.set()
        else:
            self.sync()

    def finish(self):
        self.held = False
        self.sleep_timer = asyncio.get_running_loop().call_later(2.5, self.sleep)

    def sleep(self):
        self.sleep_timer = None
        self.output_ready.clear()
        self.target = False
        self.sync()

    def sync(self):
        if self.pending is not None or self.target is None:
            return
        actual = self.read_state()
        if actual is self.target:
            self.confirmed(actual)
        elif actual is None:
            self.output_ready.clear()
            print("Voice Access: microphone state unavailable. Keep the Voice Access bar visible.", flush=True)
        elif not self.target or self.held:
            self.output_ready.clear()
            self.toggle()
            self.pending = self.target
            loop = asyncio.get_running_loop()
            # Windows can defer sleeping while it finishes the last command.
            timeout = 0.85 if self.target else 3.0
            self.confirm_timer = loop.call_later(0.15, self.confirm, loop.time() + timeout)

    def confirm(self, deadline):
        loop = asyncio.get_running_loop()
        actual = self.read_state()
        if actual is not self.pending and loop.time() < deadline:
            self.confirm_timer = loop.call_later(0.10, self.confirm, deadline)
            return
        attempted = self.pending
        self.pending = self.confirm_timer = None
        if self.target is not attempted:
            self.sync()
        elif actual is attempted:
            self.confirmed(actual)
        elif attempted and self.held and actual is False and self.wake_retries:
            self.wake_retries -= 1
            print("Voice Access: still asleep while B is held, retrying wake.", flush=True)
            self.sync()
        else:
            self.output_ready.clear()
            print("Voice Access: Windows did not confirm the microphone change.", flush=True)

    def confirmed(self, listening):
        if listening:
            self.output_ready.set()
            print("Voice Access: listening confirmed", flush=True)
        else:
            self.managed = False
            print("Voice Access: sleep confirmed", flush=True)

    def close(self):
        sleeping = self.pending is False
        for timer in (self.confirm_timer, self.sleep_timer):
            if timer:
                timer.cancel()
        self.pending = self.target = self.confirm_timer = self.sleep_timer = None
        self.held = False
        self.output_ready.clear()
        if self.managed and not sleeping and self.read_state() is True:
            self.toggle()
        self.managed = False

import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import struct
import subprocess
import time

from PIL import Image
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
EXE = Path(r"M:\ayu\tdesktop\out\MinSizeRel\AyuGram.exe")
DLL = ROOT / "bin/MinSizeRel/AyuAuroraShowcase.dll"

MSG_REGISTER = 0x8067
MSG_SHUTDOWN = 0x8068
MSG_DEMO_POINTER = 0x806B
MSG_STATS = 0x806C
MSG_DUMP_FRAME = 0x806D
MSG_ACTION = 0x806E
MSG_REPLAY_INTRO = 0x806F
MSG_NODES = 0x8070
MSG_FOCUS_ON = 0x8071
MSG_FOCUS_OFF = 0x8072

user = c.WinDLL("user32", use_last_error=True)
gdi = c.WinDLL("gdi32", use_last_error=True)
user.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
user.GetWindowThreadProcessId.restype = w.DWORD
user.IsWindowVisible.argtypes = [w.HWND]
user.GetClientRect.argtypes = [w.HWND, c.POINTER(w.RECT)]
user.GetWindowRect.argtypes = [w.HWND, c.POINTER(w.RECT)]
user.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
user.GetDC.argtypes = [w.HWND]
user.GetDC.restype = w.HDC
user.ReleaseDC.argtypes = [w.HWND, w.HDC]
user.PrintWindow.argtypes = [w.HWND, w.HDC, w.UINT]
user.SetWindowsHookExW.argtypes = [c.c_int, c.c_void_p, w.HINSTANCE, w.DWORD]
user.SetWindowsHookExW.restype = w.HANDLE
user.UnhookWindowsHookEx.argtypes = [w.HANDLE]
user.SendMessageTimeoutW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, c.POINTER(c.c_size_t)]
user.SendMessageTimeoutW.restype = w.LPARAM
user.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
user.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
user.SendMessageW.restype = w.LPARAM
user.InvalidateRect.argtypes = [w.HWND, c.c_void_p, w.BOOL]
user.SetForegroundWindow.argtypes = [w.HWND]
user.SetWindowPos.argtypes = [w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT]
user.GetDpiForWindow.argtypes = [w.HWND]
user.GetDpiForWindow.restype = w.UINT
gdi.CreateCompatibleDC.argtypes = [w.HDC]
gdi.CreateCompatibleDC.restype = w.HDC
gdi.CreateCompatibleBitmap.argtypes = [w.HDC, c.c_int, c.c_int]
gdi.CreateCompatibleBitmap.restype = w.HBITMAP
gdi.SelectObject.argtypes = [w.HDC, w.HGDIOBJ]
gdi.SelectObject.restype = w.HGDIOBJ
gdi.BitBlt.argtypes = [w.HDC, c.c_int, c.c_int, c.c_int, c.c_int, w.HDC, c.c_int, c.c_int, w.DWORD]
gdi.GetDIBits.argtypes = [w.HDC, w.HBITMAP, w.UINT, w.UINT, c.c_void_p, c.c_void_p, w.UINT]
gdi.DeleteObject.argtypes = [w.HGDIOBJ]
gdi.DeleteDC.argtypes = [w.HDC]

WINDOW_CALLBACK = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)


class BitmapHeader(c.Structure):
    _fields_ = [
        ("size", w.DWORD), ("width", w.LONG), ("height", w.LONG),
        ("planes", w.WORD), ("bits", w.WORD), ("compression", w.DWORD),
        ("image", w.DWORD), ("x", w.LONG), ("y", w.LONG),
        ("used", w.DWORD), ("important", w.DWORD),
    ]


def dict_to_bmp(memory, bitmap, width, height):
    header = BitmapHeader(c.sizeof(BitmapHeader), width, -height, 1, 32, 0, 0, 0, 0, 0, 0)
    pixels = c.create_string_buffer(width * height * 4)
    gdi.GetDIBits(memory, bitmap, 0, height, pixels, c.byref(header), 0)
    return Image.frombuffer("RGB", (width, height), pixels, "raw", "BGRX", 0, 1).copy()


def printwindow_image(hwnd):
    rect = w.RECT()
    user.GetClientRect(hwnd, c.byref(rect))
    width, height = rect.right, rect.bottom
    window_dc = user.GetDC(hwnd)
    memory = gdi.CreateCompatibleDC(window_dc)
    bitmap = gdi.CreateCompatibleBitmap(window_dc, width, height)
    previous = gdi.SelectObject(memory, bitmap)
    user.PrintWindow(hwnd, memory, 2)
    image = dict_to_bmp(memory, bitmap, width, height)
    gdi.SelectObject(memory, previous)
    gdi.DeleteObject(bitmap)
    gdi.DeleteDC(memory)
    user.ReleaseDC(hwnd, window_dc)
    return image


def screen_image(hwnd):
    rect = w.RECT()
    user.GetWindowRect(hwnd, c.byref(rect))
    width, height = rect.right - rect.left, rect.bottom - rect.top
    screen_dc = user.GetDC(0)
    memory = gdi.CreateCompatibleDC(screen_dc)
    bitmap = gdi.CreateCompatibleBitmap(screen_dc, width, height)
    previous = gdi.SelectObject(memory, bitmap)
    gdi.BitBlt(memory, 0, 0, width, height, screen_dc, rect.left, rect.top, 0x00CC0020 | 0x40000000)
    image = dict_to_bmp(memory, bitmap, width, height)
    gdi.SelectObject(memory, previous)
    gdi.DeleteObject(bitmap)
    gdi.DeleteDC(memory)
    user.ReleaseDC(0, screen_dc)
    return image


class Verification:
    def __init__(self):
        self.work = ROOT / "artifacts/native-host" / ("run-" + str(time.time_ns()))
        (self.work / "plugins").mkdir(parents=True)
        (self.work / "logs").mkdir()
        self.log = self.work / "aurora-smoke.log"
        self.stats_path = self.work / "stats.txt"
        self.dump_path = self.work / "frame.bin"
        self.nodes_path = self.work / "nodes.txt"
        self.env = os.environ.copy()
        self.env["AYU_AURORA_SMOKE"] = "1"
        self.env["AYUPL_CONSOLE"] = "0"
        self.env["AYU_AURORA_SMOKE_LOG"] = str(self.log)
        self.env["AYU_AURORA_SMOKE_OUT"] = str(self.stats_path)
        self.env["AYU_AURORA_SMOKE_DUMP"] = str(self.dump_path)
        self.env["AYU_AURORA_SMOKE_NODES"] = str(self.nodes_path)
        self.process = subprocess.Popen(
            [str(EXE), "-many", "-workdir", str(self.work)],
            cwd=self.work, env=self.env)
        self.dll = c.WinDLL(str(DLL))
        self.dll.showcaseNativeSmokeHook.restype = c.c_void_p
        self.hook = None
        self.hwnd = None
        self.thread = None
        self.report = {
            "realHostTested": True,
            "accountUsed": False,
            "liveAccountTrafficTested": False,
        }

    def find_window(self):
        found = []

        @WINDOW_CALLBACK
        def visit(hwnd, _):
            pid = w.DWORD()
            thread = user.GetWindowThreadProcessId(hwnd, c.byref(pid))
            if pid.value == self.process.pid and user.IsWindowVisible(hwnd):
                name = c.create_unicode_buffer(256)
                user.GetClassNameW(hwnd, name, 256)
                rect = w.RECT()
                user.GetClientRect(hwnd, c.byref(rect))
                if name.value.startswith("Qt") and rect.right >= 300 and rect.bottom >= 200:
                    found.append((rect.right * rect.bottom, hwnd, thread))
            return True

        user.EnumWindows(visit, 0)
        found.sort(reverse=True)
        return (found[0][1], found[0][2]) if found else (None, None)

    def send(self, message, wparam=0, lparam=0):
        result = c.c_size_t()
        ok = user.SendMessageTimeoutW(
            self.hwnd, message, wparam, lparam, 2, 5000, c.byref(result))
        return bool(ok)

    def pump(self, duration=0.05):
        end = time.time() + duration
        while time.time() < end:
            user.PostMessageW(self.hwnd, 0x000F, 0, 0)
            time.sleep(0.03)

    def read_stats(self):
        self.send(MSG_STATS)
        time.sleep(0.05)
        text = self.stats_path.read_text() if self.stats_path.exists() else ""
        stats = {}
        for line in text.strip().splitlines():
            if "=" in line:
                key, value = line.split("=", 1)
                try:
                    stats[key] = int(value)
                except ValueError:
                    stats[key] = value
        return stats

    def dump_nodes(self):
        self.send(MSG_NODES)
        time.sleep(0.05)
        nodes = []
        if not self.nodes_path.exists():
            return nodes
        for line in self.nodes_path.read_text().splitlines():
            parts = line.split()
            if len(parts) != 6:
                continue
            try:
                key = int(parts[0], 16)
                hwnd = int(parts[1], 16)
                left, top, right, bottom = (int(value) for value in parts[2:])
            except ValueError:
                continue
            if hwnd == int(self.hwnd):
                nodes.append({
                    "key": key, "left": left, "top": top,
                    "right": right, "bottom": bottom,
                    "w": right - left, "h": bottom - top,
                })
        return nodes

    def _dump_ok_count(self):
        if not self.log.exists():
            return 0
        return self.log.read_text().count("DUMP OK")

    def dump_overlay(self):
        if self.dump_path.exists():
            self.dump_path.unlink()
        before = self._dump_ok_count()
        for _ in range(80):
            self.send(MSG_DUMP_FRAME)
            time.sleep(0.02)
            if self._dump_ok_count() > before and self.dump_path.exists():
                data = self.dump_path.read_bytes()
                width, height = struct.unpack_from("<ii", data, 0)
                rgba = Image.frombuffer(
                    "RGBA", (width, height), data[8:], "raw", "BGRA", 0, 1)
                return rgba.copy()
        return None

    def choose_target(self, nodes):
        width, height = self.window_size
        candidates = [
            node for node in nodes
            if node["w"] >= 120 and node["h"] >= 32
            and node["w"] * node["h"] <= 0.34 * width * height
        ]
        buttons = [
            node for node in candidates
            if 40 <= node["h"] <= 110 and node["w"] >= 180
            and node["w"] >= 2.2 * node["h"]
            and node["top"] >= 120
        ]
        if buttons:
            return max(buttons, key=lambda node: node["w"])
        if candidates:
            return min(candidates, key=lambda node: node["w"] * node["h"])
        return None

    def analysis(self, overlay, exclude_hud=True, rect=None):
        if overlay is None:
            return {"pixels": 0, "inRect": 0, "bbox": None}
        array = np.array(overlay)
        alpha = array[..., 3].astype(np.int32)
        mask = alpha > 20
        if exclude_hud and overlay.width >= 300 and overlay.height >= 100:
            scale = self.scale
            hud_w = int(320 * scale)
            hud_h = int(110 * scale)
            mask[-hud_h:, -hud_w:] = False
        ys, xs = np.where(mask)
        result = {"pixels": int(len(xs)), "inRect": 0, "bbox": None}
        if len(xs):
            result["bbox"] = [int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())]
        if rect is not None:
            left = max(0, rect["left"] - 18)
            top = max(0, rect["top"] - 18)
            right = min(overlay.width, rect["right"] + 18)
            bottom = min(overlay.height, rect["bottom"] + 18)
            result["inRect"] = int(mask[top:bottom, left:right].sum())
        return result

    def composite(self, overlay, path):
        screen_image(self.hwnd).save(path)
        return True

    def preview(self, overlay, path):
        if overlay is None:
            return False
        array = np.array(overlay).astype(np.float32)
        alpha = array[..., 3:4] / 255.0
        width, height = overlay.size
        background = np.empty((height, width, 3), dtype=np.float32)
        background[:] = (26.0, 29.0, 46.0)
        out = array[..., :3] + background * (1.0 - alpha)
        Image.fromarray(np.clip(out, 0, 255).astype(np.uint8)).save(path)
        return True

    def run(self):
        try:
            for _ in range(120):
                if self.process.poll() is not None:
                    raise RuntimeError(f"AyuGram exited with {self.process.returncode}")
                self.hwnd, self.thread = self.find_window()
                if self.hwnd:
                    break
                time.sleep(0.2)
            assert self.hwnd, "Qt host window did not appear"
            user.SetWindowPos(self.hwnd, w.HWND(-1), 0, 0, 0, 0, 0x0002 | 0x0001 | 0x0010)
            self.hook = user.SetWindowsHookExW(
                4, c.cast(self.dll.showcaseNativeSmokeHook, c.c_void_p),
                self.dll._handle, self.thread)
            assert self.hook, c.WinError(c.get_last_error())
            assert self.send(MSG_REGISTER)
            for _ in range(40):
                if self.log.exists() and "REGISTERED" in self.log.read_text():
                    break
                self.pump(0.05)
            assert self.log.exists() and "REGISTERED" in self.log.read_text(), "plugin hook not registered"
            rect = w.RECT()
            user.GetClientRect(self.hwnd, c.byref(rect))
            self.window_size = (rect.right, rect.bottom)
            dpi = user.GetDpiForWindow(self.hwnd) or 96
            self.scale = dpi / 96.0

            target = None
            time.sleep(0.3)
            self.pump(3.0)
            width, height = self.window_size
            for y in range(40, height, 36):
                for x in range(20, width, 44):
                    user.SendMessageW(self.hwnd, 0x0200, 0, x | (y << 16))
            time.sleep(0.2)
            started = time.time()
            while time.time() - started < 15:
                nodes = self.dump_nodes()
                target = self.choose_target(nodes)
                if target and target["top"] >= 200 and target["h"] >= 50:
                    break
                time.sleep(0.3)
            if not target:
                nodes = self.dump_nodes()
                target = self.choose_target(nodes)
            assert target, "no hoverable widget node observed"
            self.target = target
            self.report["target"] = target
            self.report["observedWidgets"] = len(self.dump_nodes())

            before = self.read_stats()
            x = (target["left"] + target["right"]) // 2
            y = (target["top"] + target["bottom"]) // 2
            self.report["pointer"] = [x, y]
            self.send(MSG_DEMO_POINTER, 0, x | (y << 16))
            self.pump(0.9)
            after = self.read_stats()
            overlay = self.dump_overlay()
            hover_analysis = self.analysis(overlay, exclude_hud=True, rect=target)
            hover_delta = {
                "hoverFrames": after.get("hoverFrames", 0) - before.get("hoverFrames", 0),
                "glassFrames": after.get("glassFrames", 0) - before.get("glassFrames", 0),
                "glassBackdrop": after.get("glassBackdrop", 0) - before.get("glassBackdrop", 0),
            }
            self.report["hover"] = {"analysis": hover_analysis, "delta": hover_delta, "stats": after}
            self.composite(overlay, self.work / "hover-composite.png")
            screen_image(self.hwnd).save(self.work / "hover-screen.png")
            hover_ok = (hover_delta["hoverFrames"] > 0
                        and hover_delta["glassFrames"] > 0
                        and hover_delta["glassBackdrop"] > 0
                        and hover_analysis["inRect"] > 200)
            self.report["hoverOk"] = hover_ok

            # Click ripple.
            self.send(MSG_DEMO_POINTER, 1, x | (y << 16))
            self.pump(0.18)
            pulse_stats = self.read_stats()
            pulse_overlay = self.dump_overlay()
            pulse_analysis = self.analysis(pulse_overlay, exclude_hud=True, rect=target)
            self.report["pulse"] = {
                "delta": pulse_stats.get("pulses", 0) - after.get("pulses", 0),
                "analysis": pulse_analysis,
            }
            self.composite(pulse_overlay, self.work / "click-composite.png")
            pulse_ok = (pulse_stats.get("pulses", 0) > after.get("pulses", 0)
                        and pulse_analysis["inRect"] > 200)
            self.report["pulseOk"] = pulse_ok

            # Focus ring.
            self.send(MSG_FOCUS_ON, 0, target["key"])
            self.pump(0.35)
            focus_stats = self.read_stats()
            focus_overlay = self.dump_overlay()
            focus_analysis = self.analysis(focus_overlay, exclude_hud=True, rect=target)
            self.report["focus"] = {
                "focused": focus_stats.get("focused", 0),
                "analysis": focus_analysis,
            }
            self.composite(focus_overlay, self.work / "focus-composite.png")
            focus_ok = focus_stats.get("focused", 0) >= 1 and focus_analysis["inRect"] > 200
            self.report["focusOk"] = focus_ok
            self.send(MSG_FOCUS_OFF, 0, target["key"])
            self.pump(0.25)

            # Palette themes: dark, cute and furry (plus the rest of the cycle).
            themes = []
            for index, name in ((0, "dark"), (1, "cute"), (2, "furry")):
                self.send(MSG_ACTION, 10 + index)
                self.pump(0.25)
                theme_overlay = self.dump_overlay()
                analysis = self.analysis(theme_overlay, exclude_hud=True, rect=target)
                self.preview(theme_overlay, self.work / f"theme-{name}.png")
                themes.append({"index": index, "name": name, "pixels": analysis["inRect"]})
            for index in range(3, 7):
                self.send(MSG_ACTION, 10 + index)
                self.pump(0.1)
            self.send(MSG_ACTION, 10 + 0)
            self.pump(0.15)
            self.report["themes"] = themes
            themes_ok = all(theme["pixels"] > 200 for theme in themes)
            self.report["themesOk"] = themes_ok

            # Entrance animation replay with pointer moved off widgets.
            self.send(MSG_DEMO_POINTER, 0, 2 | (2 << 16))
            self.pump(0.5)
            intro_before = self.read_stats().get("introPlayed", 0)
            self.send(MSG_REPLAY_INTRO)
            self.pump(0.28)
            intro_after = self.read_stats()
            intro_overlay = self.dump_overlay()
            intro_analysis = self.analysis(intro_overlay, exclude_hud=True)
            self.report["intro"] = {
                "delta": intro_after.get("introPlayed", 0) - intro_before,
                "analysis": intro_analysis,
            }
            self.composite(intro_overlay, self.work / "intro-composite.png")
            intro_ok = (intro_after.get("introPlayed", 0) > intro_before
                        and intro_analysis["pixels"] > 100)
            self.report["introOk"] = intro_ok

            # Shutdown detaches hook and stops renderer without killing host.
            self.send(MSG_SHUTDOWN)
            for _ in range(40):
                if self.log.exists() and "SHUTDOWN" in self.log.read_text():
                    break
                time.sleep(0.05)
            shutdown_ok = ("SHUTDOWN" in self.log.read_text()
                           and self.process.poll() is None)
            self.report["shutdownOk"] = shutdown_ok
            self.report["screenshotCaptured"] = (self.work / "hover-composite.png").exists()
            self.report["passed"] = all([hover_ok, pulse_ok, focus_ok, themes_ok, intro_ok, shutdown_ok])
            (self.work / "verification.json").write_text(
                json.dumps(self.report, indent=2), encoding="utf-8")
            print(json.dumps(self.report, indent=2))
            assert self.report["passed"], "Aurora native host smoke failed"
        finally:
            if self.hwnd:
                user.SetWindowPos(self.hwnd, w.HWND(-2), 0, 0, 0, 0, 0x0002 | 0x0001 | 0x0010)
            if self.hook:
                user.UnhookWindowsHookEx(self.hook)
            if self.process.poll() is None:
                if self.hwnd:
                    user.PostMessageW(self.hwnd, 0x10, 0, 0)
                try:
                    self.process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    self.process.terminate()
                    self.process.wait(timeout=5)
            print("test host stopped:", self.process.returncode)
            print("artifacts:", self.work)


if __name__ == "__main__":
    Verification().run()

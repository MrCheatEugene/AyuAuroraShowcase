import argparse
import ctypes
import json
import re
import subprocess
import time
from pathlib import Path


class MemData(ctypes.Structure):
    _fields_ = [(name, ctypes.c_void_p) for name in (
        "applicationAddr", "activeUserPtr", "activeSessionPtr", "addToQueue")]


class PluginInfo(ctypes.Structure):
    _fields_ = [
        ("name", ctypes.c_wchar * 128),
        ("description", ctypes.c_wchar * 255),
        ("moduleName", ctypes.c_wchar * 128),
        ("memData", MemData),
    ]


class Options(ctypes.Structure):
    _fields_ = [(name, ctypes.c_uint32) for name in
                ("size", "enabled", "palette", "glass", "animations", "hud")]


class Stats(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("windows", ctypes.c_uint32),
        ("widgets", ctypes.c_uint32),
        ("focused", ctypes.c_uint32),
        ("introPlayed", ctypes.c_uint32),
        ("pulses", ctypes.c_uint32),
        ("hoverFrames", ctypes.c_uint32),
        ("glassFrames", ctypes.c_uint32),
        ("glassBackdrop", ctypes.c_uint32),
        ("events", ctypes.c_uint64),
        ("frames", ctypes.c_uint64),
        ("skipped", ctypes.c_uint64),
    ]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--configuration", default="MinSizeRel", choices=["Debug", "MinSizeRel"])
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    path = root / "bin" / args.configuration / "AyuAuroraShowcase.dll"
    dumpbin = Path(r"L:\VS\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\dumpbin.exe")
    dependencies = subprocess.check_output([str(dumpbin), "/dependents", str(path)], text=True)
    imports = re.findall(r"^\s+([\w.-]+\.dll)\s*$", dependencies, re.MULTILINE | re.IGNORECASE)
    assert imports and not any("qt" in item.lower() or "ayugram" in item.lower() for item in imports)
    for expected in ("gdiplus.dll", "USER32.dll", "GDI32.dll", "dwmapi.dll", "KERNEL32.dll"):
        assert any(item.lower() == expected.lower() for item in imports), expected

    dll = ctypes.WinDLL(str(path))
    exports = [
        "pluginInfo", "internalSetup", "handleRpEvent",
        "showcaseSetOptions", "showcaseGetStats", "showcaseShutdown",
        "showcaseDemoPointer", "showcaseCopyFrame", "showcaseNativeAction",
        "showcaseReplayIntro", "showcaseDumpNodes", "showcaseNativeSmokeHook",
    ]
    for symbol in exports:
        getattr(dll, symbol)

    dll.pluginInfo.restype = ctypes.POINTER(PluginInfo)
    info = dll.pluginInfo().contents
    assert ctypes.sizeof(PluginInfo) == 1056 and PluginInfo.memData.offset == 1024
    assert info.name == "Aurora Showcase"
    assert info.moduleName == "AyuAuroraShowcase.dll"
    assert not any(getattr(info.memData, name) for name, _ in MemData._fields_)

    dll.handleRpEvent.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    dll.handleRpEvent.restype = ctypes.c_int
    assert dll.handleRpEvent(None, None) == 0

    assert ctypes.sizeof(Options) == 24 and ctypes.sizeof(Stats) == 64
    dll.showcaseSetOptions.argtypes = [ctypes.POINTER(Options)]
    dll.showcaseGetStats.argtypes = [ctypes.POINTER(Stats)]
    dll.showcaseCopyFrame.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int)]
    dll.showcaseCopyFrame.restype = ctypes.c_uint32
    dll.showcaseReplayIntro.argtypes = []
    dll.showcaseDumpNodes.argtypes = [ctypes.c_wchar_p]
    dll.showcaseDumpNodes.restype = ctypes.c_bool

    options = Options()
    options.size = ctypes.sizeof(Options)
    assert options.size == 24
    options.palette = 2
    options.glass = 1
    options.animations = 1
    options.hud = 1
    dll.showcaseSetOptions(ctypes.byref(options))
    stats = Stats()
    stats.size = ctypes.sizeof(Stats)
    dll.showcaseGetStats(ctypes.byref(stats))
    assert stats.size == 64 and stats.frames == 0 and stats.windows == 0
    width = ctypes.c_int()
    height = ctypes.c_int()
    assert dll.showcaseCopyFrame(None, None, 0, ctypes.byref(width), ctypes.byref(height)) == 0
    dll.showcaseReplayIntro()
    assert dll.showcaseDumpNodes(None) is False

    # Load/start/stop cycles: the renderer thread must exit cleanly both times.
    cycles = []
    for _ in range(2):
        dll.internalSetup()
        time.sleep(0.15)
        stats = Stats()
        stats.size = ctypes.sizeof(Stats)
        dll.showcaseGetStats(ctypes.byref(stats))
        cycles.append({"windows": stats.windows, "frames": stats.frames, "events": stats.events})
        dll.showcaseShutdown()
        time.sleep(0.05)
    dll.showcaseShutdown()

    report = {
        "passed": True,
        "metadata": {"name": info.name, "moduleName": info.moduleName},
        "imports": imports,
        "cycles": cycles,
    }
    (root / "artifacts").mkdir(exist_ok=True)
    (root / "artifacts/plugin-verification.json").write_text(
        json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()

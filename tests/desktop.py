"""Smoke test the extracted package with each official OBS loader, away from the SDK."""
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

mac = sys.platform == "darwin"
packages = json.loads(Path("tests/obs-packages.json").read_text())
probe = Path("build/Release") / ("obs-load" if mac else "obs-load.exe")


def run(*cmd, **kwargs):
    subprocess.run(cmd, check=True, timeout=300, **kwargs)


def check(host, plugin, version, arch):
    qt = host / ("Frameworks/QtCore.framework/Resources/Info.plist" if mac else "Qt6Core.dll")
    if mac:
        actual = plistlib.loads(qt.read_bytes())["CFBundleVersion"]
        binary = plugin / "controlwire.plugin/Contents/MacOS/controlwire"
        runtime = binary.parent.parent / "Resources/controlwire" / version
        ws = runtime / "QtWebSockets.framework/Resources/Info.plist"
        bundled = plistlib.loads(ws.read_bytes())["CFBundleVersion"]
        exe = host / "MacOS" / probe.name
        cmd = ["arch", "-" + arch, exe, binary]
    else:
        def file_version(path):
            return subprocess.check_output(
                ["pwsh", "-NoProfile", "-Command",
                 f"(Get-Item -LiteralPath '{path}').VersionInfo.FileVersion"], text=True
            ).strip().removesuffix(".0")
        binary = plugin / "obs-plugins/64bit/controlwire.dll"
        runtime = binary.parent / "controlwire" / version
        core = (runtime / "controlwire-core.dll").read_bytes().lower()
        if b"controlwiresockets.dll" not in core or b"qt6websockets.dll" in core:
            raise RuntimeError("Core must import the private DLL name")
        actual = file_version(qt)
        bundled = file_version(runtime / "ControlWireSockets.dll")
        exe = host / probe.name
        cmd = [exe, binary.as_posix()]
    print(f"{arch} host Qt {actual}, bundled WebSockets {bundled}", flush=True)
    if actual != version or bundled != version:
        raise RuntimeError("Unexpected Qt version")
    shutil.copy2(probe, exe)
    env = dict(os.environ, PATH="/usr/bin:/bin" if mac else os.environ["SystemRoot"] + r"\System32")
    for key in list(env):
        if key.upper().startswith(("QT_", "QML", "DYLD_")):
            del env[key]
    run(*cmd, "load", cwd=exe.parent, env=env)
    # An incomplete installation must never fall back to another Qt runtime.
    missing = runtime.with_name("missing")
    runtime.rename(missing)
    try:
        run(*cmd, "reject", cwd=exe.parent, env=env)
    finally:
        missing.rename(runtime)


def frontend(base, arch):
    run("node", "desktop.mjs", base, plugin, tag, arch, cwd="gateway")


with TemporaryDirectory() as tmp:
    root = Path(tmp).resolve()
    plugin = root / "installed plugin"
    if mac:
        run("ditto", "-x", "-k", "controlwire-macos.zip", plugin)
        run("codesign", "--verify", "--deep", "--strict", plugin / "controlwire.plugin")
    else:
        run("7z", "x", "controlwire-windows-x64.zip", "-o" + str(plugin))
    for tag, spec in reversed(packages.items()):
        for suffix, digest in sorted(spec.items(), reverse=True):
            if not suffix.startswith("macOS" if mac else "Windows"):
                continue
            name = f"OBS-Studio-{tag}-{suffix}"
            print(name, flush=True)
            with TemporaryDirectory(dir=root) as work:
                base = Path(work)
                archive = base / name
                run("curl", "-fsSL", "--retry", "3", "-o", archive,
                    f"https://github.com/obsproject/obs-studio/releases/download/{tag}/{name}")
                with archive.open("rb") as f:
                    if hashlib.file_digest(f, "sha256").hexdigest() != digest:
                        raise RuntimeError("Incorrect OBS archive digest")
                if mac:
                    mount = base / "mount"
                    run("hdiutil", "attach", archive, "-readonly", "-nobrowse", "-mountpoint", mount)
                    try:
                        (base / "MacOS").mkdir()
                        (base / "Frameworks").symlink_to(mount / "OBS.app/Contents/Frameworks")
                        arch = "arm64" if "Apple" in name else "x86_64"
                        check(base, plugin, spec["qt"], arch)
                        if tag in ("31.1.0", "33.0.3"):
                            # Launch from disk like a normal installation. Rosetta
                            # and browser helpers can retain an open DMG.
                            run("ditto", mount / "OBS.app", base / "OBS.app")
                    finally:
                        run("hdiutil", "detach", mount)
                    if tag in ("31.1.0", "33.0.3"):
                        frontend(base, arch)
                else:
                    run("7z", "x", archive, "-o" + str(base))
                    check(base / "bin/64bit", plugin, spec["qt"], "x86_64")
                    if tag in ("31.1.0", "33.0.3"):
                        frontend(base, "x86_64")

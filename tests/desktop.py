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


def run(*cmd, timeout=300, **kwargs):
    subprocess.run(cmd, check=True, timeout=timeout, **kwargs)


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
    if tag == "33.0.3" and not mac:
        run("node", "desktop.mjs", base, plugin, tag, arch, "portable", cwd="gateway")
        # Keep the following installed-mode rehearsal independent of the ZIP.
        binary = base / "obs-plugins/64bit"
        (binary / "controlwire.dll").unlink()
        shutil.rmtree(binary / "controlwire")
    run("node", "desktop.mjs", base, plugin, tag, arch, "installed", cwd="gateway", timeout=480)


with TemporaryDirectory() as tmp:
    root = Path(tmp).resolve()
    plugin = root / "installed plugin"
    platform = "macos" if mac else "windows-x64"
    previous = root / "v0.1.2.zip"
    run("curl", "-fsSL", "--retry", "3", "-o", previous,
        f"https://github.com/mixxorz/controlwire/releases/download/v0.1.2/controlwire-{platform}.zip")
    digest = ("6d9b4d1061f02d2b16436ac74e10ea994915ac2ae0ef5248b3db08ca846ed6d2" if mac else
              "03c6378140205f0d6b1f09984f807efd8c270aa5c229a177332387cfe40f5f7c")
    assert hashlib.sha256(previous.read_bytes()).hexdigest() == digest
    if mac:
        run("ditto", "-x", "-k", previous, root / "previous")
    else:
        run("7z", "x", previous, "-o" + str(root / "previous"))
    if mac:
        run("ditto", "-x", "-k", "controlwire-macos.zip", plugin)
        run("codesign", "--verify", "--deep", "--strict", plugin / "controlwire.plugin")
    else:
        run("7z", "x", "controlwire-windows-x64.zip", "-o" + str(plugin))
    for tag, spec in reversed(packages.items()):
        # On macos-15 even stock OBS 32.2.2 crashes on startup under Rosetta.
        # Keep both 32.2.2 loader probes and exercise the 32.x GUI on 32.1.2.
        test_app = tag in ("31.1.0", "32.1.2" if mac else "32.2.2", "33.0.3")
        for suffix, digest in sorted(spec.items()):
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
                        if test_app:
                            # Launch from disk like a normal installation. Rosetta
                            # and browser helpers can retain an open DMG.
                            run("ditto", mount / "OBS.app", base / "OBS.app")
                    finally:
                        run("hdiutil", "detach", mount)
                    if test_app:
                        frontend(base, arch)
                else:
                    run("7z", "x", archive, "-o" + str(base))
                    check(base / "bin/64bit", plugin, spec["qt"], "x86_64")
                    if test_app:
                        frontend(base, "x86_64")

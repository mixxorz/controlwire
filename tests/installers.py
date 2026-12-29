"""Native installer checks. Only called in a newly created hosted-runner OBS home."""
import filecmp
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import time

assert os.environ.get("RUNNER_ENVIRONMENT") == "github-hosted"
assert os.environ.get("GITHUB_ACTIONS") == "true"
mode, base, pkg, home, tag = sys.argv[1:]
base, pkg, home = map(Path, (base, pkg, home))
mac = sys.platform == "darwin"
repo = Path(__file__).resolve().parents[1]
version = next(line.split("=")[1] for line in (repo / "build/CMakeCache.txt").read_text().splitlines()
               if line.startswith("CMAKE_PROJECT_VERSION:STATIC="))
old = pkg.parent / "previous"
flags = ["/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"]
if mac:
    setup = repo / f"ControlWire-{version}-macOS-universal.pkg"
    target = home / "plugins/controlwire.plugin"
    system = Path("/Library/Application Support/obs-studio/plugins/controlwire.plugin")
    source = pkg / "controlwire.plugin"
else:
    import winreg

    setup = repo / f"ControlWire-{version}-Windows-x64.exe"
    shared = Path(os.environ["ProgramData"]) / "obs-studio/plugins/controlwire"
    legacy = shared / "bin/64bit"
    target = shared if tag.startswith("33.") else legacy
    manual = base / "obs-plugins/64bit"
    source = pkg / "obs-plugins/64bit"
    app = Path(os.environ["ProgramFiles"]) / "ControlWire"
    uninstall_key = (r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"
                     r"\com.github.mixxorz.controlwire_is1")


def run(*args, **kwargs):
    subprocess.run(args, check=True, timeout=90, **kwargs)


def install():
    if mac:
        # Run as the normal runner user. Never sudo or allow a system-wide install.
        assert os.getuid() != 0 and not system.exists()
        run("installer", "-pkg", setup, "-target", "CurrentUserHomeDirectory")
        assert target.stat().st_uid == os.getuid() and not system.exists()
        run("codesign", "--verify", "--deep", "--strict", target)
        run("lipo", target / "Contents/MacOS/controlwire", "-verify_arch", "arm64", "x86_64")
        info = plistlib.loads((target / "Contents/Info.plist").read_bytes())
        assert info["CFBundleShortVersionString"] == version == info["CFBundleVersion"]
        legal = target / "Contents/Resources/Legal"
    else:
        run(setup, *flags, f"/OBSDir={base}")
        assert not (manual / "controlwire.dll").exists()
        assert not list((manual / "controlwire").rglob("*.dll"))
        assert list(shared.rglob("controlwire.dll")) == [target / "controlwire.dll"]
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, uninstall_key) as key:
            assert winreg.QueryValueEx(key, "DisplayVersion")[0] == version
            command = winreg.QueryValueEx(key, "UninstallString")[0].strip('"')
            assert Path(command) == next(app.glob("unins*.exe"))
        legal = app
    for name in ("source.zip", "LICENSE", "THIRD_PARTY.md", "GPL-3.0.txt", "LGPL-3.0.txt",
                 "qtwebsockets-everywhere-src-6.8.3.tar.xz", "qtwebsockets-everywhere-src-6.11.1.tar.xz"):
        assert filecmp.cmp(legal / name, pkg / name, shallow=False), name
    for file in source.rglob("*"):
        dest = target / file.relative_to(source)
        if file.is_symlink():
            assert dest.readlink() == file.readlink()
        elif file.is_file():
            assert filecmp.cmp(file, dest, shallow=False), dest


def check_removed():
    # Inno may retain empty directories, especially after a reinstall.
    # Check the loader, private libraries, support files and uninstaller.
    leftovers = list(shared.rglob("*.dll")) + [p for p in app.rglob("*") if p.is_file()]
    assert not leftovers, leftovers
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, uninstall_key):
            raise AssertionError("Uninstall entry remains")
    except FileNotFoundError:
        pass


def remove():
    if mac:
        shutil.rmtree(target)  # documented removal of the single bundle
        assert not target.exists()
    else:
        uninstaller, = app.glob("unins*.exe")
        run(uninstaller, *flags)
        for _ in range(50):
            if not uninstaller.exists():
                break
            time.sleep(0.1)
        check_removed()


def rehearse():
    assert setup.is_file()
    print(tag, "testing", setup.name, flush=True)
    if mac:
        assert not target.exists() and not system.exists()
    else:
        check_removed()
        marker = base / "portable_mode.txt"
        marker.touch()
        for path in (base, base / "absent", None):
            args = [f"/OBSDir={path}"] if path else []
            assert subprocess.run([setup, *flags, *args], timeout=30).returncode != 0
            assert not list(shared.rglob("*.dll"))
        marker.unlink()
        for file in (setup, source / "controlwire.dll"):
            pe = file.read_bytes()
            offset = int.from_bytes(pe[60:64], "little")
            assert pe[offset:offset+6] == b"PE\0\0\x64\x86", file  # AMD64
        actual = subprocess.check_output(
            ["pwsh", "-NoProfile", "-Command",
             f"(Get-Item -LiteralPath '{setup}').VersionInfo.FileVersionRaw.ToString()"], text=True
        ).strip()
        assert actual == f"{version}.0", actual

    # Confirm an unrelated plugin and local files survive the entire migration.
    markers = [home / path for path in ("plugin_config/controlwire/device.json",
               "plugin_config/controlwire/tasks.json", "basic/profiles/Other/basic.ini",
               "basic/scenes/Other.json", "plugins/other/untouched")]
    for path in markers:
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("x") as f:
            f.write("fixture")
    install()
    remove()
    if mac:
        run("ditto", old / "controlwire.plugin", target)
        stale = target / "Contents/Resources/obsolete"
        stale.touch()
    else:
        shutil.copytree(old / "obs-plugins/64bit", manual, dirs_exist_ok=True)
        (manual / "controlwire/keep.txt").touch()
        # Simulate the other ProgramData layout after an OBS major upgrade.
        other = legacy if target == shared else shared
        shutil.copytree(old / "obs-plugins/64bit", other, dirs_exist_ok=True)
    install()
    install()
    if mac:
        assert not stale.exists()
    else:
        assert (manual / "controlwire/keep.txt").exists()
        assert not list((other / "controlwire").rglob("*.dll"))
    for path in markers:
        assert path.read_text() == "fixture"
        path.unlink()
    print(tag, version, "clean, removal, ZIP upgrade, reinstall, retained settings OK", flush=True)


if mode == "install":
    rehearse()
elif mode == "remove":
    remove()
    for path in ("plugin_config/controlwire/device.json", "plugin_config/controlwire/tasks.json",
                 "basic/profiles/Rehearsal/basic.ini", "basic/scenes/Rehearsal.json"):
        assert (home / path).is_file()
    print(tag, "removal after OBS exit preserved local configuration", flush=True)

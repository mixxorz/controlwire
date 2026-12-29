#!/usr/bin/env bash
set -euo pipefail
download() {
  curl -fsSL --retry 4 "$1" -o "$2"
  python -c "import hashlib, pathlib; assert hashlib.sha256(pathlib.Path('$2').read_bytes()).hexdigest() == '$3'"
}
package_version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' build/CMakeCache.txt | tr -d '\r')
[[ "$package_version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
cp -R docs LICENSE GPL-3.0.txt LGPL-3.0.txt THIRD_PARTY.md README.md dist/
git archive --format=zip --output=dist/source.zip HEAD
for version in 6.8.3 6.11.1; do
  hash=fc6310c1b12d6e22a31062727aa6574ed69239d036c8a4247b3b089902709b11
  if [[ "$version" == 6.11.1 ]]; then
    hash=243e3aa11924c8c5c1645e892f62d013caa3766c57512ca926d5b58146646fbf
  fi
  src=qtwebsockets-everywhere-src-$version.tar.xz
  download "https://download.qt.io/archive/qt/${version%.*}/$version/submodules/$src" "build/$src" "$hash"
  # Keep the corresponding source with every download, excluding Qt test keys.
  python - "$src" <<'PY'
import sys, tarfile
with tarfile.open("build/" + sys.argv[1]) as source, tarfile.open("dist/" + sys.argv[1], "w:xz") as output:
    for entry in source:
        if not entry.name.endswith((".key", ".cert")):
            output.addfile(entry, source.extractfile(entry) if entry.isfile() else None)
PY
done

# Use native trust stores via the matching TLS plugins from OBS's Qt builds.
# The template already verified the 2025-07-11 (6.8.3) dependency archive.
deps=https://github.com/obsproject/obs-deps/releases/download/2026-10-23
base=https://download.qt.io/online/qtsdkrepository
if [[ "$RUNNER_OS" == Windows ]]; then
  download "$base/windows_x86/desktop/qt6_6111/qt6_6111_msvc2022_64/qt.qt6.6111.addons.qtwebsockets.win64_msvc2022_64/6.11.1-0-202605090529qtwebsockets-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z" \
    ws.7z 0cd0f67275e56473ba81ee75c2d7b1ece97eb580b124df0435522ef81af2cd7f
  download "$deps/windows-deps-qt6-2026-10-23-x64.zip" qt.zip \
    78cd7a138464bb6edcdd3b85fcd63a5a7c69e369629963f3bc395bab74fb3f47
  dir=dist/obs-plugins/64bit/controlwire
  tls=tls/qschannelbackend.dll
  7z x qt.zip -oqt "plugins/$tls"
  mkdir -p "$dir"/{6.8.3,6.11.1}/tls
  cp "sdk/.deps/obs-deps-qt6-2025-07-11-x64/plugins/$tls" "$dir/6.8.3/$tls"
  cp "qt/plugins/$tls" "$dir/6.11.1/$tls"
  7z x ws.7z -ows bin/Qt6WebSockets.dll
  cp "$QT_ROOT_DIR/bin/Qt6WebSockets.dll" "$dir/6.8.3/ControlWireSockets.dll"
  cp ws/bin/Qt6WebSockets.dll "$dir/6.11.1/ControlWireSockets.dll"
  (cd dist && 7z a ../controlwire-windows-x64.zip . -tzip)
  iscc="${ISCC:-C:/Program Files/Inno Setup 7/ISCC.exe}"
  if [[ "${GITHUB_ACTIONS:-}" == true ]]; then
    # Hosted Windows images ship Inno 6, which only builds 32-bit launchers.
    download https://github.com/jrsoftware/issrc/releases/download/is-7_1_1/innosetup-7.1.1-x64.exe \
      build/inno.exe 8a5a6711c3766a6e5fb74f280ba0e3551e719ce94538d901fdbd1f8f9920b3f0
    MSYS2_ARG_CONV_EXCL="*" ./build/inno.exe /CURRENTUSER /VERYSILENT /SUPPRESSMSGBOXES /NORESTART \
      "/DIR=$(cygpath -w "$PWD/build/inno7")"
    iscc=build/inno7/ISCC.exe
  fi
  MSYS2_ARG_CONV_EXCL="*" "$iscc" "/DVersion=$package_version" packaging/windows.iss
else
  download "$base/mac_x64/desktop/qt6_6111/qt6_6111/qt.qt6.6111.addons.qtwebsockets.clang_64/6.11.1-0-202605090526qtwebsockets-MacOS-MacOS_15-Clang-MacOS-MacOS_15-X86_64-ARM64.7z" \
    ws.7z 43e0a0bed24b5dbd7db8f8be8e39cb6d936b1068ce0d47af6ce040add004c930
  download "$deps/macos-deps-qt6-2026-10-23-universal.tar.xz" qt.tar.xz \
    b216560cea8497207f9fc350c713716fb84aec6b973bb0ff8ac6add7734abad5
  tls=tls/libqsecuretransportbackend.dylib
  tar -xf qt.tar.xz "plugins/$tls"
  mkdir ws
  (cd ws && cmake -E tar xf ../ws.7z)
  test -L ws/lib/QtWebSockets.framework/QtWebSockets
  plugin=dist/controlwire.plugin
  loader="$plugin/Contents/MacOS/controlwire"
  lipo "$loader" -verify_arch arm64 x86_64
  otool -L "$loader"
  if otool -L "$loader" | grep -q QtWebSockets; then exit 1; fi
  for version in 6.8.3 6.11.1; do
    dir="$plugin/Contents/Resources/controlwire/$version"
    qt="$QT_ROOT_DIR"
    if [[ "$version" == 6.11.1 ]]; then qt=ws; fi
    sdk=sdk/.deps/obs-deps-qt6-2025-07-11-universal
    if [[ "$version" == 6.11.1 ]]; then sdk=.; fi
    mkdir -p "$dir/tls"
    cp "$sdk/plugins/$tls" "$dir/$tls"
    lipo "$dir/$tls" -verify_arch arm64 x86_64
    otool -L "$dir/$tls"
    codesign --force --sign - "$dir/$tls"
    fw=QtWebSockets.framework
    ditto "$qt/lib/$fw" "$dir/$fw"
    core="$dir/controlwire-core.dylib"
    ws="$fw/Versions/A/QtWebSockets"
    lipo "$core" -verify_arch arm64 x86_64
    lipo "$dir/$ws" -verify_arch arm64 x86_64
    install_name_tool -change "@rpath/$ws" "@loader_path/$ws" "$core"
    otool -L "$core"
    codesign --force --sign - "$dir/$fw"
    codesign --force --sign - "$core"
  done
  plist="$plugin/Contents/Info.plist"
  plutil -replace CFBundleVersion -string "$package_version" "$plist"
  plutil -replace CFBundleShortVersionString -string "$package_version" "$plist"
  legal="$plugin/Contents/Resources/Legal"
  mkdir -p "$legal"
  cp dist/{LICENSE,*GPL-3.0.txt,THIRD_PARTY.md,source.zip,qtwebsockets-*.tar.xz} "$legal/"
  codesign --force --sign - "$plugin"
  codesign --verify --deep --strict "$plugin"
  ditto -c -k --sequesterRsrc dist controlwire-macos.zip
  bash packaging/macos.sh "$package_version"
fi

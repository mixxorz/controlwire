#!/usr/bin/env bash
# Run from the checkout root after signing and verifying the complete bundle.
set -euo pipefail
version=$1
work=build/installer
plugins="Library/Application Support/obs-studio/plugins"
mkdir -p "$work/root/$plugins"
ditto dist/controlwire.plugin "$work/root/$plugins/controlwire.plugin"

# Replace one bundle in place, including when upgrading a manual ZIP.
# Never relocate to a matching bundle in Downloads, or update Qt separately.
cat > "$work/components.plist" <<EOF
<plist version="1.0"><array><dict>
  <key>RootRelativeBundlePath</key><string>$plugins/controlwire.plugin</string>
  <key>BundleIsRelocatable</key><false/>
  <key>BundleIsVersionChecked</key><false/>
  <key>BundleHasStrictIdentifier</key><true/>
  <key>BundleOverwriteAction</key><string>upgrade</string>
</dict></array></plist>
EOF
id=com.github.mixxorz.controlwire
pkgbuild --root "$work/root" --component-plist "$work/components.plist" \
  --identifier "$id" --version "$version" "$work/controlwire.pkg"

# OBS's macOS plugin template uses the current user's home domain only.
cat > "$work/distribution.xml" <<EOF
<installer-gui-script minSpecVersion="1">
  <title>ControlWire $version for OBS Studio</title>
  <options hostArchitectures="arm64,x86_64" customize="never" allow-external-scripts="no"/>
  <domains enable_currentUserHome="true" enable_anywhere="false" enable_localSystem="false"/>
  <choices-outline><line choice="plugin"/></choices-outline>
  <choice id="plugin" title="ControlWire"><pkg-ref id="$id"/></choice>
  <pkg-ref id="$id" version="$version">#controlwire.pkg</pkg-ref>
</installer-gui-script>
EOF
productbuild --distribution "$work/distribution.xml" --package-path "$work" \
  "ControlWire-$version-macOS-universal.pkg"

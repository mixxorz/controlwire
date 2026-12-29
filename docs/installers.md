# Install, upgrade or remove ControlWire

Quit OBS before installing or removing the plugin. Back up the OBS configuration privately. A saved pairing or armed cue can become active again the next time OBS starts. Disarm in **Tools → ControlWire** before switching installations or moving a computer to a different service.

## macOS

Open the universal package from the account that runs OBS. Apple Installer targets the current user's home only. Do not run it with sudo. The package replaces this bundle.

```text
~/Library/Application Support/obs-studio/plugins/controlwire.plugin
```

To install manually, extract the Mac ZIP and replace the entire bundle in that folder. Do not merge files inside the bundle. To uninstall, use **Finder → Go → Go to Folder** to open the parent folder and move only `controlwire.plugin` to the Trash. No changes to OBS.app or the system Library are required.

## Windows x64

For a regular installation, run Setup and select the OBS root, normally `C:\Program Files\obs-studio`. Setup uses the selected executable and Qt versions to choose the layout under `%ProgramData%\obs-studio\plugins\controlwire`.

| Installed OBS | Location relative to that folder |
| --- | --- |
| 33.0.x | `controlwire.dll` |
| 31.1.x and 32.x | `bin\64bit\controlwire.dll` |

Keep the private `controlwire` runtime directory beside the DLL. Rerun Setup after switching OBS versions. The installation is machine-wide. If using 31/32 alongside 33, select the older supported installation so both can discover the legacy layout. Setup cannot isolate two installed copies. For silent installation, pass `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /OBSDir="C:\Program Files\obs-studio"`.

Setup migrates the old DLL and private dependencies from the selected installation's `obs-plugins\64bit` folder. Check other installations separately. The loose `Qt6WebSockets.dll` shipped with v0.1.0 could also be used by another plugin. Setup leaves it alone. Only remove it if you know it came from ControlWire and nothing else needs it.

For portable OBS, including a shortcut that uses `--portable`, use the manual ZIP in that instance. Setup rejects portable marker files but cannot detect how a shortcut will launch OBS. Avoid combining manual and installer copies. To remove a manual install, remove only `obs-plugins\64bit\controlwire.dll` and ControlWire's private runtime files from the adjacent `controlwire` folder. For an installer copy use **Settings → Apps → Installed apps → ControlWire → Uninstall**.

## Verify and retain settings

Restart OBS and check **Tools → ControlWire**. Verify the device, armed state and scheduled tasks before going live. If the menu is missing, check that ControlWire is enabled in OBS's plugin manager where available. Review only the ControlWire lines in the OBS log. Never share the contents of the pairing file.

Removing the plugin retains the OBS profile, scenes, and `plugin_config/controlwire` including the device credential and schedule state. Uninstalling does not revoke a credential. Portable OBS has its own configuration.

## Build and layout references

The desktop [workflow](../.github/workflows/ci.yml) uses the same staged binaries for ZIPs and native packages. Use Xcode with `pkgbuild` and `productbuild` on Mac, or the Windows SDK and Inno Setup 7 on Windows. CI pins version 7.1.1. Set `ISCC` to the compiler path if installed elsewhere locally. The CMake project version determines package versions. CI runs without signing secrets. The Mac bundle is ad hoc signed. Neither installer carries a verified publisher signature or Apple notarization.

The [OBS Plugins Guide](https://obsproject.com/kb/plugins-guide) describes manual locations. See the actual [31.1 loader](https://github.com/obsproject/obs-studio/blob/31.1.0/frontend/widgets/OBSBasic.cpp#L132-L174), [32.2 loader](https://github.com/obsproject/obs-studio/blob/32.2.2/frontend/widgets/OBSBasic.cpp#L143-L186), [33 Windows loader](https://github.com/obsproject/obs-studio/blob/33.0.3/frontend/plugin-manager/PluginModuleLoader_Windows.cpp), [33 Mac loader](https://github.com/obsproject/obs-studio/blob/33.0.3/frontend/plugin-manager/PluginModuleLoader_MacOS.mm) and [OBS installer template](https://github.com/obsproject/obs-plugintemplate/blob/3e7d7ac3b5342cd7d9b88890b9c70b472d1520fc/cmake/macos/resources/distribution.in).

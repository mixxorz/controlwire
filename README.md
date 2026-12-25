# ControlWire
**Remote Control for OBS Studio**

Call OBS over HTTPS and leave timed cues on the OBS computer. ControlWire is an independent native plugin and a small Cloudflare Worker. It needs no inbound port. Keep the built-in obs-websocket module installed and leave its network server off.

The plugin owns scheduled tasks. They survive restarts and run during a gateway outage. **OBS must be running and ready**, and the machine must be awake. Local disarm blocks remote OBS changes and skips due cues. No stream, social account or cloud deployment is configured by this project.

## Start here

1. Run the [isolated rehearsal](docs/development.md). It creates a temporary OBS home, loopback-only destination and new credentials. It never invokes StartStream.
2. For a real installation, use the [GitHub deployment guide](docs/deploy.md). Only a reviewed, manual run on main can use the production environment. Generate distinct device and automation tokens.
3. Close OBS and install the matching build. Start OBS and open **Tools → ControlWire**. Paste the WSS origin, device ID and **device** token. Choose **Save and connect**. Expect **Connected**. On subsequent launches the plugin reconnects automatically.
4. From the controller, supply the matching HTTPS origin, device ID and **automation** token via a secret store. Check the device clock, armed state, supported requests and stream state before sending commands.

```sh
base="$CW_ORIGIN/v1/devices/$CW_DEVICE"
curl -sS -H "Authorization: Bearer $CW_TOKEN" "$base/status"
curl -sS -H "Authorization: Bearer $CW_TOKEN" -H 'Content-Type: application/json' \
  --data '{}' "$base/obs/GetStreamStatus"
```

Look for `online`, `stateHealthy` and `armed` all true. Check `requestStatus.result` and `responseData.outputActive`. See the [API and failure semantics](docs/protocol.md) and [Sunday runbook](docs/sunday.md). **Never blindly retry a command after a timeout.**

## Installation

Use the CI artifact for your platform and extract its inner archive. Close OBS before installing. Test on a spare installation first.

**Windows x64 and macOS** target official OBS 31.1.x through 33.0.x with Qt **6.8.3** or **6.11.1**. One download per platform includes both runtimes. ControlWire checks the Qt version running inside OBS and declines to load on an unknown version. See [tested builds and compatibility](docs/development.md#desktop-compatibility).

| Platform | Install |
| --- | --- |
| Windows x64 | Merge the archive's `obs-plugins` folder into the OBS installation directory. Keep `controlwire.dll` and the entire adjacent `controlwire` folder together. If upgrading from v0.1.0, remove the old loose `Qt6WebSockets.dll` only if it came from ControlWire and no other plugin needs it. Leave OBS's own Qt files alone. |
| macOS arm64 or Intel | Replace the entire `controlwire.plugin` bundle in `~/Library/Application Support/obs-studio/plugins/`. CI uses ad hoc signing only. The bundle is not notarized. Prefer a local build if macOS blocks the test artifact. |
| Linux x64 | For native Debian OBS, install `libqt6websockets6` and copy the archive's `controlwire` folder into `~/.config/obs-studio/plugins/`. Flatpak is untested. |

A complete installation includes the native Qt TLS backend. If the panel reports **TLS unavailable**, reinstall the whole package. For a certificate error check the gateway hostname, system clock and trust chain. Keep certificate verification enabled. HTTP 401 means the device credential was rejected. HTTP 403 can indicate the wrong device ID, role or an access policy. Share only the ControlWire diagnostic lines, never credentials.

To pause automation use **Disarm schedules and remote changes**. To retire a cue select it under **Scheduled Tasks** and choose **Cancel selected task permanently**. This works while disconnected. Disarming cannot undo a command OBS has already accepted. Changing profiles or scene collections does not swap the schedule. Check every input, scene and destination again after switching.

## Verification and limits

Linux OBS 30.2.3, obs-websocket 5.5.2 and Qt 6.8.2 were exercised via a local Worker runtime and HTTPS/WSS. The WSS-only module found 146 supported requests. The isolated tests also paired, cancelled and disarmed through the OBS Tools panel. Tests cover a subset, including a scene change and explicit mute. Desktop CI runs scheduler tests and opens the packaged plugin with the official OBS libraries. [The application rehearsal](docs/development.md#desktop-compatibility) tests a saved configuration against a local Worker. Desktop panel interaction, real stream startup and public broadcast timing still need hands-on verification. Review the [architecture and security notes](docs/protocol.md) before granting operator access.

ControlWire is licensed under [GPL-2.0-or-later](LICENSE). See [third-party notices](THIRD_PARTY.md). This is an independent project with no endorsement from the OBS Project.

# Build and rehearse locally

Use Node 24, CMake 3.22+, a C++17 compiler and Qt 6.4+ matching OBS. On Debian 13 the following packages support the full test. Use an isolated development machine.

```sh
sudo apt-get install cmake g++ libobs-dev obs-studio obs-plugins qt6-base-dev qt6-websockets-dev libgl1-mesa-dri xvfb xauth openssl
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCW_LOOPBACK=OFF
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
cd gateway
npm ci
npm run check
npm test
xvfb-run -a node obs.mjs
xvfb-run -a node obs.mjs ../build/controlwire.so --override
xvfb-run -a node obs.mjs ../build/controlwire.so --panel
./node_modules/.bin/wrangler deploy --dry-run --outdir ../build/worker
```

The C++ scheduler tests also build with only Qt Core and `-DCW_PLUGIN=OFF`. They cover dates, gaps/folds, ordering, file locking, validation, disarm, crash recovery, privacy and duplicate IDs. `npm test` bundles the actual Worker into Miniflare, attaches a mock plugin and tests authorization, payloads, correlation, limits, timeout and socket replacement.

The OBS tests create a temporary HOME and XDG config, new TLS certificate, local Miniflare instance, plugin settings, profile and loopback RTMP destination. They check the network listener is disabled, verify the destination via operator access, and never call StartStream. They create a new scene and inactive FFmpeg media source with no file. The first test kills only its own OBS child to simulate a crash, restarts, then shuts down the gateway while a cue is pending. The second uses an immediate mute through the API to exercise the same OBS source signal used by the mixer. The third opens Tools → ControlWire, enters the test credentials, pairs, cancels one cue and clicks Disarm before another. All three check clean shutdown. A separate test-only host module trusts the temporary certificate within the isolated OBS process. The production plugin keeps normal TLS verification. The tests remove their temporary homes. A real operator should also rehearse clicking the panel's disarm and cancel controls, checking the physical mixer and confirming the actual destination.

## Interactive development

For an isolated OBS installation, reconfigure with `cmake -B build -DCW_LOOPBACK=ON` and rebuild. Install the test module with `cmake --install build --prefix "$HOME/.config/obs-studio/plugins"` from the repository root. Make sure HOME points to the test user. Generate two grants as in [deployment](deploy.md) and set `GRANTS='[...entries...]'` in the ignored `gateway/.dev.vars`. From `gateway` run `npm run dev` and use `ws://127.0.0.1:8787` and `http://127.0.0.1:8787` for OBS and curl. The dev build permits cleartext only on 127.0.0.1. Never use production credentials in it.

## Package

For a WSS-only Linux release, from the root run the following.

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DCW_LOOPBACK=OFF
cmake --build build-release --parallel 2
cmake --install build-release --prefix dist
cp LICENSE README.md THIRD_PARTY.md dist/
cp -R docs dist/
tar -czf controlwire-linux-x64.tar.gz -C dist .
```

## Desktop compatibility

| Official OBS packages in CI | Qt runtime in OBS | ControlWire add-on |
| --- | --- | --- |
| 31.1.0, 32.0.4, 32.1.2 | 6.8.3 | Qt WebSockets 6.8.3 |
| 32.2.2, 33.0.3 | 6.11.1 | Qt WebSockets 6.11.1 |

These samples cover Windows x64 and both Mac architectures. Check the runtime Qt line in the OBS log when testing a different point release. The exact Qt build matters. For example, the v0.1.0 add-on needs `QObjectPrivate(int)` while Qt 6.11.1 exports `QObjectPrivate(QtPrivate_6_11_1)`. The same constructor changed on Windows. Replacing OBS's own Qt libraries can break the rest of OBS.

The [desktop CI job](../.github/workflows/ci.yml) builds against the public OBS 31.1.1 and Qt 6.8.3 APIs using Visual Studio 2022 x64 or Xcode. Follow the job through [packaging](../.github/package-desktop.sh), including the pinned add-on archives and sources. A bare CMake install lacks the runtime dependencies.

The small entry module asks Qt Core for its runtime version before loading the implementation. Each version directory holds the same implementation linked to the adjacent add-on. macOS resolves the framework relative to the implementation. Windows imports a plugin-specific DLL name so a different plugin's Qt6WebSockets.dll cannot satisfy that import. OBS includes Qt Network but omits its native TLS plugins. When Qt has no registered backend, the entry module loads the matching Secure Transport (macOS) or Schannel (Windows) plugin by absolute path. The backend registers with Qt Network for the process lifetime. No global plugin search paths or certificate settings are changed by ControlWire. The remaining Qt libraries come from OBS. This keeps TLS verification, socket callbacks, timeouts and frame limits on the existing Qt implementation. OBS's in-process request API does not provide an outbound WebSocket client. Linux continues to use distribution-matched Qt libraries.

To support another Qt build, verify the official packages, add the exact WebSockets binary and corresponding source with pinned hashes, then extend the loader allowlist, package paths and [test matrix](../tests/obs-packages.json) together. [The probe](../tests/obs-load.cpp) opens the extracted plugin using the distribution's libobs module loader, initializes it, then shuts down. A second run removes the selected runtime and expects rejection. The probe has no frontend and opens no profile.

The separate [application rehearsal](../gateway/desktop.mjs) runs only on disposable GitHub-hosted runners. It runs the [installer checks](../tests/installers.py) in a fresh user home, launches the installed plugin on OBS 31.1.0, 32.1.2 (Mac), 32.2.2 (Windows) and 33.0.3, and checks a portable Windows ZIP separately on 33.0.3. On macos-15, [OBS 32.2.2 under Rosetta crashed on startup even without external plugins](https://github.com/mixxorz/controlwire/actions/runs/52518363205/job/162481225623). Both Mac builds of 32.2.2 retain the loader probe.

The rehearsal launches the official app with saved disposable device settings, a single scene and an unreachable loopback stream destination. A separate test-only module adds one ephemeral CA to Qt in that process. It is absent from the distributed plugin. No operating system trust settings change. The test rejects a certificate from a different CA before HTTP, connects to the local Worker over WSS, checks authenticated status and three read-only requests over HTTPS, forces a socket disconnect and repeats those checks. On 33.0.3 the installed plugin must also reconnect after restarting the OBS process. The desktop test does not exercise clicking the Tools panel or graceful shutdown. Before distributing, also verify Tools → ControlWire and clean shutdown in the graphical app. Windows builds are unsigned. Mac builds use ad hoc signing. Never package a loopback build or credential file.

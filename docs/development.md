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

The [desktop CI job](../.github/workflows/ci.yml) is the Windows and macOS build recipe. It configures the pinned upstream plugin template to fetch and build the OBS SDK, then uses Qt 6.8.3 with WebSockets for ControlWire. Reproduce the matching matrix row using Visual Studio 2022 x64 or Xcode and the Qt SDK in QT_ROOT_DIR. Build Release, run CTest and install into dist. Keep the matching Qt WebSockets runtime with the module and preserve the macOS framework symlinks. Check the plugin loads, sees the native API, negotiates WSS with a trusted certificate and shuts down cleanly on each host before distributing. The Windows artifacts are unsigned and the Mac artifact uses local ad hoc signing. Never package a loopback build or a credential file.

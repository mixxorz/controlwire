// CI-only. Launch the official OBS app in a disposable hosted runner account.
// Neither the TLS fixture nor any test key is in the distributed plugin.
import assert from "node:assert/strict";
import { spawn, execFileSync } from "node:child_process";
import { once } from "node:events";
import {
  mkdtempSync,
  readFileSync,
  writeFileSync,
  mkdirSync,
  rmSync,
  readdirSync,
  cpSync,
  renameSync,
} from "node:fs";
import { tmpdir, homedir } from "node:os";
import { resolve, dirname, join } from "node:path";
import { setTimeout as wait } from "node:timers/promises";
import { createServer, setDefaultCACertificates } from "node:tls";
import net from "node:net";
import { fixture } from "./fixture.mjs";

assert.equal(process.env.RUNNER_ENVIRONMENT, "github-hosted");
assert.equal(process.env.GITHUB_ACTIONS, "true");
const [base, pkg, version, arch, mode] = process.argv.slice(2);
const installed = mode === "installed";
const mac = process.platform === "darwin";
const host = "127.0.0.1";
const root = mac
  ? join(homedir(), "Library/Application Support/obs-studio")
  : installed
    ? join(process.env.APPDATA, "obs-studio")
    : join(base, "config/obs-studio");
const exe = join(
  base,
  mac ? "OBS.app/Contents/MacOS/OBS" : "bin/64bit/obs64.exe",
);
const scratch = mkdtempSync(join(tmpdir(), "controlwire-"));
function openssl(...args) {
  execFileSync("openssl", args, { cwd: scratch, stdio: "ignore" });
}
function selfSigned(id) {
  // Do not inherit machine-specific openssl.cnf extensions. Duplicate
  // basicConstraints from the system profile invalidate certificates.
  writeFileSync(
    join(scratch, "loopback.cnf"),
    `[req]
distinguished_name=dn
prompt=no
x509_extensions=local
[dn]
CN=127.0.0.1
[local]
basicConstraints=critical,CA:TRUE
subjectAltName=IP:127.0.0.1,DNS:localhost
extendedKeyUsage=serverAuth
subjectKeyIdentifier=hash
`,
  );
  openssl(
    "req",
    "-x509",
    "-newkey",
    "rsa:2048",
    "-nodes",
    "-config",
    "loopback.cnf",
    "-days",
    "1",
    "-sha256",
    "-keyout",
    id + ".key",
    "-out",
    id + ".pem",
  );
}
const read = (name) => readFileSync(join(scratch, name), "utf8");
function put(name, data) {
  const path = join(root, name);
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, typeof data === "string" ? data : JSON.stringify(data), {
    mode: 0o600,
  });
}
const listen = async (server) => {
  server.listen(0, host);
  await once(server, "listening");
  return server.address().port;
};
let obs,
  mf,
  relay,
  bad,
  log = "",
  leaked = false;
const sockets = new Set();
function logs() {
  try {
    return (
      log +
      readdirSync(join(root, "logs"))
        .map((f) => readFileSync(join(root, "logs", f), "utf8"))
        .join("\n")
    );
  } catch {
    return log;
  }
}
async function until(predicate, label, seconds = 45) {
  for (let n = 0; n < seconds * 4; n++) {
    if (obs && (obs.exitCode !== null || obs.signalCode))
      throw Error("OBS exited " + (obs.signalCode ?? obs.exitCode));
    if (await predicate()) return;
    await wait(250);
  }
  throw Error("Timed out waiting for " + label);
}
// Never reuse, overwrite or clean up an existing OBS home.
mkdirSync(dirname(root), { recursive: true });
mkdirSync(root, { mode: 0o700 });
try {
  const installer = (op) =>
    execFileSync(
      "python",
      ["../tests/installers.py", op, base, pkg, root, version],
      {
        stdio: "inherit",
      },
    );
  if (installed) installer("install");
  selfSigned("controlwire-ca");
  selfSigned("untrusted");
  setDefaultCACertificates([read("controlwire-ca.pem")]);
  const gateway = await fixture({
    https: true,
    httpsCert: read("controlwire-ca.pem"),
    httpsKey: read("controlwire-ca.key"),
  });
  mf = gateway.mf;
  const { api, tokens, origin } = gateway;
  assert.match(origin, /^https:\/\/127\.0\.0\.1:/);
  const goodPort = Number(new URL(origin).port);
  const [before, status] = await api("status");
  assert.equal(before, 200);
  assert.equal(status.online, false);
  console.log(version, arch, "Trusted HTTPS gateway ready, device offline");
  bad = createServer(
    { cert: read("untrusted.pem"), key: read("untrusted.key") },
    (s) => {
      s.on("error", () => {});
      s.on("data", () => {
        leaked = true;
      });
    },
  );
  let port = await listen(bad);
  // Relay the encrypted byte stream unchanged, switching endpoints only
  // between TCP connections. Terminate the live WSS connection to test retry.
  relay = net.createServer((client) => {
    const upstream = net.connect(port, host);
    sockets.add(client);
    client.on("close", () => {
      sockets.delete(client);
      upstream.destroy();
    });
    upstream.on("close", () => client.destroy());
    client.on("error", () => client.destroy());
    upstream.on("error", () => upstream.destroy());
    client.pipe(upstream).pipe(client);
  });
  const address = await listen(relay);
  const config =
    "[General]\nMacOSPermissionsDialogLastShown=1\nFirstRun=true\nEnableAutoUpdates=false\n[Basic]\nProfile=Rehearsal\nProfileDir=Rehearsal\nSceneCollection=Rehearsal\nSceneCollectionFile=Rehearsal\nConfigOnNewProfile=false\n";
  put("global.ini", config);
  put("user.ini", config);
  put(
    "basic/profiles/Rehearsal/basic.ini",
    "[General]\nName=Rehearsal\n[Video]\nBaseCX=640\nBaseCY=360\nOutputCX=640\nOutputCY=360\n",
  );
  put("basic/profiles/Rehearsal/service.json", {
    type: "rtmp_custom",
    settings: { server: "rtmp://127.0.0.1:1/isolated", key: "offline" },
  });
  put("basic/scenes/Rehearsal.json", {
    name: "Rehearsal",
    sources: [{ name: "Rehearsal", id: "scene", settings: { items: [] } }],
    current_scene: "Rehearsal",
    current_program_scene: "Rehearsal",
  });
  put("plugin_config/obs-websocket/config.json", {
    server_enabled: false,
    first_load: false,
  });
  put("plugin_config/controlwire/device.json", {
    device: "studio",
    origin: "wss://" + host + ":" + address,
    token: tokens.device,
  });
  if (mac) {
    const plugins = join(root, "plugins");
    execFileSync("ditto", [
      resolve("../build/Release/cw-test-ca.plugin"),
      join(plugins, "cw-test-ca.plugin"),
    ]);
  } else {
    if (!installed)
      cpSync(join(pkg, "obs-plugins"), join(base, "obs-plugins"), {
        recursive: true,
      });
    cpSync(
      resolve("../build/Release/cw-test-ca.dll"),
      join(base, "obs-plugins/64bit/cw-test-ca.dll"),
    );
  }
  const env = {
    ...process.env,
    CW_TEST_CA: join(scratch, "controlwire-ca.pem"),
    PATH: mac ? "/usr/bin:/bin" : process.env.SystemRoot + "\\System32",
  };
  for (const key of Object.keys(env))
    if (/^(QT_|QML|DYLD_|OBS_)/i.test(key)) delete env[key];
  const args = [
    "--multi",
    "--disable-updater",
    "--disable-shutdown-check",
    "--disable-missing-files-check",
  ];
  function launch() {
    obs = spawn(
      mac ? "/usr/bin/arch" : exe,
      mac
        ? ["-" + arch, exe, ...args]
        : installed
          ? args
          : ["--portable", ...args],
      { env, cwd: dirname(exe) },
    );
    for (const s of [obs.stdout, obs.stderr])
      s.on("data", (chunk) => (log += chunk));
  }
  async function stop() {
    const closed = once(obs, "exit");
    obs.kill("SIGKILL");
    await closed;
    obs = null;
    await until(
      async () => (await api("status"))[1].online === false,
      "offline",
    );
  }
  launch();
  // Cold Rosetta translation of OBS's browser module can take over two
  // minutes before ControlWire starts. Time startup separately from TLS.
  if (mac && arch === "x86_64")
    await until(
      () => logs().includes("[ControlWire] In-process API ready"),
      "OBS startup under Rosetta",
      220,
    );
  await until(
    () => logs().includes("[ControlWire] TLS certificate validation failed"),
    "untrusted TLS rejection",
    150,
  );
  assert.equal(leaked, false);
  assert.equal((await api("status"))[1].online, false);
  console.log(version, arch, "untrusted certificate rejected before HTTP");
  port = goodPort;
  async function verify() {
    await until(async () => {
      const [status, result] = await api("status");
      return status === 200 && result.online && result.stateHealthy;
    }, "healthy OBS connection");
    const send = async (type) => {
      const [status, result] = await api("obs/" + type, "POST", {});
      assert.equal(status, 200);
      assert.equal(result.requestStatus.result, true);
      return result.responseData;
    };
    assert.ok((await send("GetVersion")).obsVersion.startsWith(version));
    assert.equal((await send("GetStreamStatus")).outputActive, false);
    assert.ok(
      (await send("GetSceneList")).scenes.some(
        (s) => s.sceneName === "Rehearsal",
      ),
    );
    console.log(
      version,
      arch,
      "HTTPS status online + stateHealthy, GetVersion, inactive GetStreamStatus, GetSceneList passed",
    );
  }
  await verify();
  for (const s of sockets) s.destroy();
  await until(async () => (await api("status"))[1].online === false, "offline");
  console.log("Forced WSS disconnect observed");
  await verify();
  assert.equal(leaked, false);
  if (installed) {
    if (version === "33.0.3") {
      await stop();
      launch();
      await verify();
      console.log(version, arch, "installed plugin survived OBS restart");
    }
    await stop();
    installer("remove");
  }
  assert.ok(!Object.values(tokens).some((t) => logs().includes(t)));
  assert.ok(logs().includes("[CW test] Added ephemeral CA"));
  if (mac)
    assert.ok(
      logs().includes("Rosetta translation used: " + (arch === "x86_64")),
    );
} catch (e) {
  if (mac && obs?.signalCode) {
    // Compare against vanilla OBS on the same disposable runner.
    renameSync(join(root, "plugins"), join(scratch, "disabled"));
    const baseline = spawn("/usr/bin/arch", ["-" + arch, exe,
      "--multi", "--disable-updater", "--disable-shutdown-check",
    ], { cwd: dirname(exe), stdio: "ignore" });
    const timer = setTimeout(() => baseline.kill("SIGKILL"), 30000);
    await once(baseline, "exit");
    clearTimeout(timer);
    console.error("Without external plugins", baseline.signalCode ?? baseline.exitCode);
    await wait(6000);
    for (const dir of [join(homedir(), "Library/Logs/DiagnosticReports"), "/Library/Logs/DiagnosticReports"]) {
      try {
        for (const file of readdirSync(dir).filter(f => /^OBS-.*[.]ips$/.test(f))) {
          const data = readFileSync(join(dir, file), "utf8");
          const report = JSON.parse(data.slice(data.indexOf("\n") + 1));
          if (![obs.pid, baseline.pid].includes(report.pid)) continue;
          console.error(report.pid === obs.pid ? "Installed" : "Vanilla", report.exception?.type);
          for (const f of report.threads[report.faultingThread].frames.slice(0, 16)) {
            console.error(report.usedImages[f.imageIndex]?.name, f.imageOffset, f.symbol?.slice(0, 90));
          }
        }
      } catch { /* Reports may be unavailable on hosted runners. */ }
    }
  }
  // Limit startup diagnostics to framework names from the disposable OBS process.
  if (mac && obs?.pid && obs.exitCode === null) {
    try {
      const sample = join(scratch, "startup.txt");
      execFileSync("sample", [String(obs.pid), "1", "10", "-file", sample], {
        timeout: 5000,
        stdio: "ignore",
      });
      const frames = [
        ...readFileSync(sample, "utf8").matchAll(/\(in ([a-zA-Z0-9_. -]+)\)/g),
      ];
      console.error(
        "Startup modules",
        [...new Set(frames.map((m) => m[1]))].slice(0, 35),
      );
    } catch {
      /* OBS may already have exited. */
    }
  }
  console.error(
    logs()
      .split("\n")
      .filter(
        (l) =>
          /ControlWire|CW test|error:|Qt Version|Rosetta|OpenGL|D3D11|obs-browser|obs-websocket|Camera|capture|[Vv]irtual|not supported|TLS|failed|OBS Studio/i.test(
            l,
          ) && !/authorization|bearer|token|credential|password/i.test(l),
      )
      .map((l) => l.replace(/[a-z0-9_-]{40,}/gi, "[redacted]"))
      .slice(-40)
      .join("\n"),
  );
  throw e;
} finally {
  if (obs && obs.exitCode === null && !obs.signalCode) {
    const closed = once(obs, "exit");
    obs.kill("SIGKILL");
    await closed;
  }
  relay?.close();
  bad?.close();
  for (const s of sockets) s.destroy();
  if (mf) await mf.dispose();
  for (const dir of [scratch, root])
    rmSync(dir, { recursive: true, force: true, maxRetries: 5 });
}

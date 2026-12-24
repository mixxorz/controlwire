// Run only under a fresh Xvfb display. Everything is scoped to this process.
import assert from "node:assert/strict";
import { spawn, execFileSync } from "node:child_process";
import { once } from "node:events";
import {
  mkdtempSync,
  readFileSync,
  writeFileSync,
  copyFileSync,
  mkdirSync,
  rmSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { resolve } from "node:path";
import { setTimeout as wait } from "node:timers/promises";
import { setDefaultCACertificates } from "node:tls";
import { fixture } from "./fixture.mjs";

const home = mkdtempSync(tmpdir() + "/cw-");
const root = home + "/.config/obs-studio";
const config = root + "/plugin_config/controlwire";
const bin = root + "/plugins/controlwire/bin/64bit";
const panel = process.argv.includes("--panel");
const helper = root + "/plugins/cw-fixture/bin/64bit";
mkdirSync(helper, { recursive: true });
copyFileSync(resolve("../build/cw-fixture.so"), helper + "/cw-fixture.so");
const profile = root + "/basic/profiles/Rehearsal";
for (const dir of [config, bin, profile]) mkdirSync(dir, { recursive: true });
copyFileSync(
  resolve(process.argv[2] || "../build/controlwire.so"),
  bin + "/controlwire.so",
);
writeFileSync(
  root + "/global.ini",
  "[General]\nFirstRun=true\nEnableAutoUpdates=false\n[Basic]\nProfile=Rehearsal\nProfileDir=Rehearsal\nSceneCollection=Rehearsal\nSceneCollectionFile=Rehearsal\nConfigOnNewProfile=false\n",
);
writeFileSync(profile + "/basic.ini", "[General]\nName=Rehearsal\n");
writeFileSync(
  profile + "/service.json",
  JSON.stringify({
    type: "rtmp_custom",
    settings: { server: "rtmp://127.0.0.1:1/isolated", key: "offline" },
  }),
);
execFileSync(
  "openssl",
  [
    "req",
    "-x509",
    "-newkey",
    "rsa:2048",
    "-nodes",
    "-subj",
    "/CN=127.0.0.1",
    "-addext",
    "subjectAltName=IP:127.0.0.1",
    "-keyout",
    home + "/key",
    "-out",
    home + "/cert",
    "-days",
    "1",
  ],
  { stdio: "ignore" },
);
const cert = readFileSync(home + "/cert", "utf8");
setDefaultCACertificates([cert]);
const { origin, api, mf, tokens } = await fixture({
  https: true,
  httpsCert: cert,
  httpsKey: readFileSync(home + "/key", "utf8"),
});
assert.match(origin, /^https:\/\/127\.0\.0\.1:/);
if (!panel)
  writeFileSync(
    config + "/device.json",
    JSON.stringify({
      device: "studio",
      origin: origin.replace("https", "wss"),
      token: tokens.device,
    }),
  );
let obs,
  log = "",
  disposed = false;
const state = () => JSON.parse(readFileSync(config + "/tasks.json"));
const stop = async () => {
  if (obs && obs.exitCode === null && !obs.signalCode) {
    const done = once(obs, "exit");
    obs.kill("SIGKILL");
    await done;
  }
};
async function start() {
  log = "";
  obs = spawn(
    "obs",
    [
      "--multi",
      "--disable-shutdown-check",
      "--disable-updater",
      "--disable-missing-files-check",
    ],
    {
      env: {
        ...process.env,
        HOME: home,
        XDG_CONFIG_HOME: home + "/.config",
        XDG_DATA_HOME: home + "/.local/share",
        XDG_CACHE_HOME: home + "/.cache",
        ...(panel
          ? {
              CW_TEST_PANEL: "1",
              CW_TEST_ORIGIN: origin.replace("https", "wss"),
              CW_TEST_DEVICE: tokens.device,
            }
          : {}),
        CW_TEST_CA: home + "/cert",
      },
    },
  );
  for (const stream of [obs.stdout, obs.stderr])
    stream.on("data", (buf) => (log += buf));
  for (let n = 0; n < 120; n++) {
    await wait(150);
    if (obs.exitCode !== null || obs.signalCode) break;
    const [code, result] = await api("status", "GET", undefined, "operator");
    if (code === 200 && result.online) {
      assert.ok(result.stateHealthy);
      assert.ok(result.availableRequests.includes("SetInputMute"));
      console.log("HTTPS → WSS → OBS ready", result.availableRequests.length);
      return;
    }
  }
  throw Error("OBS failed to pair");
}
async function send(type, data = {}, role = "operator") {
  const [code, body] = await api("obs/" + type, "POST", data, role);
  assert.equal(code, 200, JSON.stringify(body));
  assert.equal(body.requestStatus.code, 100);
  return body.responseData;
}
function spec(seconds, steps, deadlineSeconds = 15) {
  return {
    schedule: {
      at:
        new Date(Date.now() + seconds * 1000).toISOString().split(".")[0] + "Z",
    },
    steps,
    deadlineSeconds,
  };
}
const inputName = "Rehearsal Mic";
const sceneName = "Rehearsal Stage";
const mute = {
  requestType: "SetInputMute",
  requestData: { inputName, inputMuted: true },
};
try {
  await start();
  assert.equal(
    JSON.parse(readFileSync(root + "/plugin_config/obs-websocket/config.json"))
      .server_enabled,
    false,
  );
  assert.equal((await api("status", "GET", undefined, "a".repeat(43)))[0], 401);
  assert.equal((await api("obs/GetStreamServiceSettings", "POST", {}))[0], 403);
  assert.equal(
    (await send("GetStreamServiceSettings")).streamServiceSettings.server,
    "rtmp://127.0.0.1:1/isolated",
  );
  assert.equal(
    (await send("GetStreamStatus", {}, "automation")).outputActive,
    false,
  );
  const weekly = { weekday: 7, time: "09:49:30", zone: "Asia/Manila" };
  for (const [id, schedule, expected] of [
    ["weekly-open", weekly, 200],
    ["weekly-bounded", { ...weekly, until: "2099-12-31" }, 200],
    ["weekly-invalid", { ...weekly, until: "2099-02-29" }, 400],
  ]) {
    const [status, result] = await api("tasks/" + id, "PUT", {
      schedule,
      steps: [{ requestType: "GetStreamStatus" }],
    });
    assert.equal(status, expected, id + ": " + JSON.stringify(result));
    if (status === 200) {
      assert.deepEqual(state().tasks[id].spec.schedule, schedule);
      assert.match(result.next, /T01:49:30Z$/);
    } else {
      assert.equal(result.error, "invalid_weekly");
      assert.equal(state().tasks[id], undefined);
    }
    console.log(id, status);
  }
  await send("CreateScene", { sceneName });
  await send("CreateInput", {
    sceneName,
    inputName,
    inputKind: "ffmpeg_source",
    inputSettings: { is_local_file: true },
    sceneItemEnabled: false,
  });
  await send("SetInputMute", { inputName, inputMuted: false }, "automation");
  const test = spec(180, [{ requestType: "GetStreamStatus" }]);
  assert.equal((await api("tasks/manage", "PUT", test))[0], 200);
  assert.ok((await api("tasks"))[1].tasks.manage);
  assert.equal((await api("tasks/manage/disable", "POST"))[1].enabled, false);
  assert.equal((await api("tasks/manage/enable", "POST"))[1].enabled, true);
  assert.equal((await api("tasks/manage/run", "POST"))[1].result, "success");
  assert.equal((await api("tasks/manage", "GET"))[1].history[0].manual, true);
  const broken = {
    ...test,
    steps: [
      { requestType: "GetInputMute", requestData: { inputName: "Missing" } },
      { requestType: "SetCurrentProgramScene", requestData: { sceneName } },
    ],
  };
  assert.equal((await api("tasks/manage", "PATCH", broken))[0], 200);
  const failure = await api("tasks/manage/run", "POST");
  assert.equal(failure[0], 422);
  assert.equal(failure[1].codes.length, 1);
  assert.notEqual(
    (await send("GetCurrentProgramScene")).currentProgramSceneName,
    sceneName,
  );
  assert.equal((await api("tasks/manage", "DELETE"))[0], 200);
  assert.equal((await api("tasks/manage", "PUT", test))[0], 409);
  console.log("Task CRUD, run-now, ordered stop and retired ID OK");
  const sequence = spec(4, [
    { requestType: "SetCurrentProgramScene", requestData: { sceneName } },
    mute,
  ]);
  const first = await api("tasks/cue", "PUT", sequence);
  assert.equal(first[0], 200, JSON.stringify(first));
  assert.deepEqual(state().tasks.cue, first[1]);
  assert.deepEqual(await api("tasks/cue", "PUT", sequence), first);
  await wait(4700);
  assert.equal(
    (await send("GetInputMute", { inputName }, "automation")).inputMuted,
    true,
  );
  assert.equal(
    (await send("GetCurrentProgramScene")).currentProgramSceneName,
    sceneName,
  );
  assert.deepEqual(
    state().tasks.cue.history.map((x) => x.codes),
    [[100, 100]],
  );
  console.log("Scene, input, persistence, idempotency OK");
  if (panel || process.argv.includes("--override")) {
    const unmute = {
      requestType: "SetInputMute",
      requestData: { inputName, inputMuted: false },
    };
    if (panel) {
      const cancel = spec(100, [unmute]);
      assert.equal((await api("tasks/cancel-cue", "PUT", cancel))[0], 200);
      for (let i = 0; i < 25 && state().tasks["cancel-cue"]; i++)
        await wait(100);
      assert.equal((await api("tasks/cancel-cue", "PUT", cancel))[0], 409);
      console.log("Tools panel pairing and local cancellation OK");
    } else await send("SetInputMute", unmute.requestData);
    const hold = panel ? "panel-cue" : "hold";
    assert.equal(
      (await api("tasks/" + hold, "PUT", spec(3, [unmute])))[0],
      200,
    );
    if (!panel) await send("SetInputMute", mute.requestData);
    await wait(3600);
    assert.equal((await api("status"))[1].armed, false);
    assert.equal(state().tasks[hold].history[0].result, "missed");
    assert.equal((await send("GetInputMute", { inputName })).inputMuted, true);
    assert.equal(
      (await api("obs/SetInputMute", "POST", unmute.requestData))[0],
      409,
    );
    console.log(
      panel
        ? "Tools panel disarm suppressed scheduled unmute."
        : "Manual mute held. Local disarm suppressed scheduled unmute.",
    );
  } else {
    const read = { requestType: "GetStreamStatus" };
    assert.equal((await api("tasks/next", "PUT", spec(8, [read])))[0], 200);
    assert.equal(
      (await api("tasks/expired", "PUT", spec(2, [read], 1)))[0],
      200,
    );
    await stop();
    await wait(3600);
    await start();
    await wait(4500);
    assert.equal(state().tasks.expired.history[0].result, "missed");
    assert.equal(state().tasks.next.history[0].result, "success");
    console.log("Crash restart, expired and future cues OK");
    assert.equal((await api("tasks/offline", "PUT", spec(3, [read])))[0], 200);
    await mf.dispose();
    disposed = true;
    await wait(3700);
    assert.equal(state().tasks.offline.history[0].result, "success");
    console.log("Gateway outage OK");
  }
  const cleanExit = once(obs, "exit");
  obs.kill("SIGINT");
  const grace = setTimeout(() => obs.kill("SIGKILL"), 10000);
  const [code, signal] = await cleanExit;
  clearTimeout(grace);
  assert.equal(code, 0, "OBS shutdown failed, signal: " + signal);
  console.log("Clean OBS shutdown OK");
} catch (e) {
  console.error(
    log
      .split("\n")
      .filter((l) =>
        /ControlWire|controlwire|SSL|error:|websocket|scene|profile/i.test(l),
      )
      .slice(-30)
      .join("\n"),
  );
  throw e;
} finally {
  await stop();
  if (!disposed) await mf.dispose();
  rmSync(home, { recursive: true, force: true });
}

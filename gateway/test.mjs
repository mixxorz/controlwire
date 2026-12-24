import { test } from "node:test";
import assert from "node:assert/strict";
import { once } from "node:events";
import { WebSocket } from "ws";
import { fixture } from "./fixture.mjs";

test("Worker → Durable Object → mock plugin", async (t) => {
  const { base, api, headers, mf } = await fixture();
  t.after(() => mf.dispose());
  await t.test("authentication, role and device scope", async () => {
    assert.equal(
      (await api("status", "GET", undefined, "x".repeat(43)))[0],
      401,
    );
    assert.equal((await api("status", "GET", undefined, "device"))[0], 403);
    assert.equal((await api("connect"))[0], 403);
    assert.equal(
      (
        await fetch(base.replace("studio", "other") + "status", {
          headers: headers("automation"),
        })
      ).status,
      403,
    );
    assert.equal(
      (await api("obs/GetStreamServiceSettings", "POST", {}))[0],
      403,
    );
    assert.equal(
      (
        await api("tasks/test", "PUT", {
          steps: [{ requestType: "CallVendorRequest" }],
        })
      )[0],
      403,
    );
    assert.equal((await api("obs/GetVersion", "POST", []))[0], 400);
    assert.equal(
      (await api("obs/GetVersion", "POST", { x: "x".repeat(33000) }))[0],
      413,
    );
  });
  await t.test("offline is not dispatched", async () => {
    assert.deepEqual(await api("status"), [200, { online: false }]);
    assert.deepEqual(await api("obs/GetVersion", "POST", {}), [
      503,
      { error: "offline", outcome: "not_dispatched" },
    ]);
  });
  const connect = async () => {
    const ws = new WebSocket(base.replace("http", "ws") + "connect", {
      headers: headers("device"),
    });
    await once(ws, "open");
    return ws;
  };
  const ws = await connect();
  t.after(() => ws.terminate());
  const queue = [];
  ws.on("message", (raw) => queue.push(JSON.parse(raw)));
  async function take(n) {
    for (let i = 0; i < 100 && queue.length < n; i++)
      await new Promise((r) => setTimeout(r, 10));
    assert.equal(queue.length, n);
    return queue.splice(0);
  }
  const answer = (msg, body) =>
    ws.send(JSON.stringify({ cid: msg.cid, status: 200, body }));
  await t.test("out-of-order replies and untouched operator data", async () => {
    const payload = { list: [1, "two"], role: "device", cid: "spoof" };
    const a = api("obs/GetStreamServiceSettings", "POST", payload, "operator");
    const b = api("status");
    const frames = await take(2);
    const obs = frames.find((m) => m.op === "obs");
    assert.deepEqual(obs.data, payload);
    assert.equal(obs.role, "operator");
    for (const m of frames.reverse()) answer(m, { op: m.op });
    assert.deepEqual(await a, [200, { op: "obs" }]);
    assert.deepEqual(await b, [200, { op: "status" }]);
  });
  await t.test("task routes and backpressure", async () => {
    const paths = [
      ["GET", ""],
      ["GET", "/x"],
      ["PUT", "/x"],
      ["PATCH", "/x"],
      ["POST", "/x/run"],
      ["POST", "/x/enable"],
      ["POST", "/x/disable"],
      ["DELETE", "/x"],
    ];
    const promises = paths.map(([method, path]) => api("tasks" + path, method));
    const pending = await take(8);
    assert.deepEqual(pending.map((m) => m.op).sort(), [
      "create",
      "delete",
      "disable",
      "edit",
      "enable",
      "get",
      "run",
      "tasks",
    ]);
    assert.equal((await api("status"))[0], 429);
    pending.forEach((m) => answer(m, {}));
    await Promise.all(promises);
  });
  await t.test("timeout and replacement never retry", async () => {
    const r = await api("obs/StartStream", "POST", {});
    assert.deepEqual(r, [504, { error: "timeout", outcome: "unknown" }]);
    const [late] = await take(1);
    answer(late, {});
    const pending = api("obs/StopStream", "POST", {});
    await take(1);
    const next = await connect();
    assert.deepEqual(await pending, [
      502,
      { error: "disconnected", outcome: "unknown" },
    ]);
    next.close();
    await once(next, "close");
  });
});

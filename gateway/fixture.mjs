import { createHash, randomBytes } from "node:crypto";
import { build } from "esbuild";
import { Miniflare } from "miniflare";

export async function fixture(options = {}) {
  const tokens = {};
  const grants = ["automation", "operator", "device"].map((role) => {
    const token = (tokens[role] = randomBytes(32).toString("base64url"));
    return {
      role,
      device: "studio",
      sha256: createHash("sha256").update(token).digest("hex"),
    };
  });
  const { outputFiles } = await build({
    entryPoints: ["src/index.ts"],
    bundle: true,
    write: false,
    format: "esm",
    external: ["cloudflare:workers"],
  });
  const mf = new Miniflare({
    host: "127.0.0.1",
    workers: [
      {
        config: {
          name: "controlwire",
          compatibilityDate: "2025-11-01",
          manifest: {
            mainModule: "worker.js",
            modules: {
              "worker.js": { type: "esm", contents: outputFiles[0].text },
            },
          },
          exports: { Device: { type: "durable-object", storage: "sqlite" } },
          env: {
            DEVICES: {
              type: "durable-object",
              worker: "controlwire",
              exportName: "Device",
            },
            GRANTS: { type: "text", value: JSON.stringify(grants) },
          },
        },
      },
    ],
    ...options,
  });
  const origin = (await mf.ready).origin;
  const base = origin + "/v1/devices/studio/";
  const headers = (role) => ({
    Authorization: "Bearer " + (tokens[role] ?? role),
  });
  const api = async (path, method = "GET", data, role = "automation") => {
    const res = await fetch(base + path, {
      method,
      headers: headers(role),
      body: JSON.stringify(data),
    });
    return [res.status, await res.json()];
  };
  return { mf, origin, base, headers, tokens, api };
}

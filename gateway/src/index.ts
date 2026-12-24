import { DurableObject } from "cloudflare:workers";

type Role = "device" | "automation" | "operator";
type Grant = { device: string; role: Role; sha256: string };
type Env = { DEVICES: DurableObjectNamespace<Device>; GRANTS?: string };
const limit = 32768;
const timeout = 8000;
const automation = new Set([
  "GetVersion",
  "GetStats",
  "GetStreamStatus",
  "StartStream",
  "StopStream",
  "GetSceneList",
  "GetCurrentProgramScene",
  "SetCurrentProgramScene",
  "GetInputList",
  "GetInputMute",
  "SetInputMute",
]);

function reply(data: object, status = 200) {
  return Response.json(data, {
    status,
    headers: { "Cache-Control": "no-store" },
  });
}
function failure(error: string, status: number, outcome = "not_dispatched") {
  return reply({ error, outcome }, status);
}
function grants(env: Env): Grant[] {
  try {
    const list: Grant[] = JSON.parse(env.GRANTS ?? "[]");
    if (
      Array.isArray(list) &&
      list.every(
        (g) =>
          g &&
          typeof g.device === "string" &&
          ["operator", "automation", "device"].includes(g.role) &&
          /^[a-f0-9]{64}$/.test(g.sha256),
      ) &&
      new Set(list.map((g) => g.sha256)).size === list.length
    )
      return list;
  } catch {}
  return [];
}

function route(method: string, path: string) {
  if (method === "GET" && ["connect", "status", "tasks"].includes(path))
    return { op: path };
  const [resource, id, action, extra] = path.split("/");
  if (!id || extra !== undefined) return;
  if (
    resource === "obs" &&
    method === "POST" &&
    action === undefined &&
    /^[A-Za-z][A-Za-z0-9]{0,95}$/.test(id)
  )
    return { op: "obs", requestType: id };
  if (resource !== "tasks" || !/^[A-Za-z0-9_-]{1,64}$/.test(id)) return;
  if (
    method === "POST" &&
    action &&
    ["enable", "disable", "run"].includes(action)
  )
    return { op: action, id };
  if (action !== undefined) return;
  switch (method) {
    case "GET":
      return { op: "get", id };
    case "PUT":
      return { op: "create", id };
    case "PATCH":
      return { op: "edit", id };
    case "DELETE":
      return { op: "delete", id };
  }
}
async function body(req: Request) {
  const reader = req.body?.getReader();
  if (!reader) return {};
  const bytes = new Uint8Array(limit);
  let len = 0;
  while (true) {
    const { done, value } = await reader.read();
    if (done) break;
    if (value.length + len > limit) {
      void reader.cancel();
      return null;
    }
    bytes.set(value, len);
    len += value.length;
  }
  if (!len) return {};
  const data = JSON.parse(
    new TextDecoder("utf-8", { fatal: true }).decode(bytes.subarray(0, len)),
  );
  if (!data || typeof data !== "object" || Array.isArray(data)) throw Error();
  return data;
}

export default {
  async fetch(req: Request, env: Env): Promise<Response> {
    const match = /^\/v1\/devices\/([\w-]{1,64})\/(.+)$/.exec(
      new URL(req.url).pathname,
    );
    const command = match && route(req.method, match[2]);
    if (!match || !command) return failure("route", 404);
    const device = match[1];
    const token = /^Bearer ([\w-]{43})$/.exec(
      req.headers.get("Authorization") ?? "",
    )?.[1];
    if (!token) return failure("unauthorized", 401);
    const hash = await crypto.subtle.digest(
      "SHA-256",
      new TextEncoder().encode(token),
    );
    const digest = [...new Uint8Array(hash)]
      .map((x) => x.toString(16).padStart(2, "0"))
      .join("");
    const grant = grants(env).find((g) => g.sha256 === digest);
    if (!grant) return failure("unauthorized", 401);
    const { role } = grant;
    if (
      grant.device !== device ||
      (role === "device") !== (command.op === "connect")
    )
      return failure("forbidden", 403);
    const stub = env.DEVICES.get(env.DEVICES.idFromName(device));
    if (role === "device") {
      if (req.headers.get("Upgrade")?.toLowerCase() !== "websocket")
        return failure("websocket_required", 426);
      return stub.fetch("https://device/connect", {
        headers: { Upgrade: "websocket", "X-Key": digest, "X-Device": device },
      });
    }
    if (
      command.requestType &&
      role === "automation" &&
      !automation.has(command.requestType)
    )
      return failure("forbidden", 403);
    let data;
    try {
      data = await body(req);
    } catch {
      return failure("json_object_required", 400);
    }
    if (!data) return failure("too_large", 413);
    if (
      role === "automation" &&
      ["create", "edit"].includes(command.op) &&
      Array.isArray(data.steps) &&
      data.steps.some(
        (s: { requestType: string }) => !automation.has(s?.requestType),
      )
    )
      return failure("forbidden", 403);
    try {
      return await stub.fetch("https://device/command", {
        method: "POST",
        body: JSON.stringify({ ...command, role, data }),
      });
    } catch {
      return failure("gateway", 502, "unknown");
    }
  },
} satisfies ExportedHandler<Env>;

type Pending = { socket: WebSocket; finish: (result: Response) => void };
export class Device extends DurableObject<Env> {
  private pending = new Map<string, Pending>();
  async fetch(req: Request) {
    if (req.headers.get("Upgrade") === "websocket") {
      const pair = new WebSocketPair();
      for (const old of this.ctx.getWebSockets())
        this.drop(old, 4001, "replaced");
      pair[1].serializeAttachment({
        sha256: req.headers.get("X-Key"),
        device: req.headers.get("X-Device"),
      });
      this.ctx.acceptWebSocket(pair[1]);
      return new Response(null, { status: 101, webSocket: pair[0] });
    }
    const command = await req.json<{ op: string }>();
    const socket = this.ctx
      .getWebSockets()
      .find((s) => s.readyState === WebSocket.OPEN);
    if (socket) {
      const key = socket.deserializeAttachment();
      if (
        !grants(this.env).some(
          (g) =>
            g.device === key.device &&
            g.sha256 === key.sha256 &&
            g.role === "device",
        )
      ) {
        this.drop(socket, 4003, "revoked");
        return failure("offline", 503);
      }
    }
    if (!socket)
      return command.op === "status"
        ? reply({ online: false })
        : failure("offline", 503);
    if (this.pending.size >= 8) return failure("busy", 429);
    const cid = crypto.randomUUID();
    const frame = JSON.stringify({
      ...command,
      cid,
      expires: Date.now() + timeout,
    });
    return new Promise<Response>((resolve) => {
      const finish = (result: Response) => {
        clearTimeout(timer);
        this.pending.delete(cid);
        resolve(result);
      };
      const timer = setTimeout(
        () => finish(failure("timeout", 504, "unknown")),
        timeout,
      );
      this.pending.set(cid, { socket, finish });
      try {
        socket.send(frame);
      } catch {
        finish(failure("transport", 502, "unknown"));
      }
    });
  }
  webSocketMessage(socket: WebSocket, message: string | ArrayBuffer) {
    if (
      typeof message !== "string" ||
      new TextEncoder().encode(message).length > 512 * 1024
    )
      return this.drop(socket, 1009, "limit");
    try {
      const { cid, status, body } = JSON.parse(message);
      const pending = this.pending.get(cid);
      if (!pending || pending.socket !== socket) return;
      if (
        ![200, 400, 403, 404, 409, 413, 422, 429, 500, 503].includes(status) ||
        !body ||
        typeof body !== "object"
      )
        throw Error();
      pending.finish(reply(body, status));
    } catch {
      this.drop(socket, 1002, "invalid");
    }
  }
  webSocketClose(socket: WebSocket) {
    this.drop(socket, 1000, "closed");
  }
  webSocketError(socket: WebSocket) {
    this.drop(socket, 1011, "error");
  }
  private drop(socket: WebSocket, code: number, reason: string) {
    for (const p of this.pending.values())
      if (p.socket === socket)
        p.finish(failure("disconnected", 502, "unknown"));
    try {
      socket.close(code, reason);
    } catch {}
  }
}

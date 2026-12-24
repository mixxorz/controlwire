# Protocol, architecture and security

## Request path

A controller sends HTTPS with `Authorization: Bearer <token>` and an optional JSON object body. The Worker hashes each high-entropy credential, matches one device and role, and routes through `DEVICES.idFromName(device)`. One Durable Object per installation accepts a single outbound plugin WSS connection with the [hibernation API](https://developers.cloudflare.com/durable-objects/best-practices/websockets/). Idle sockets survive eviction. Pending HTTP responses and timers are transient. There is no queue, task database or cloud clock driving automation.

The plugin connects to `GET /v1/devices/{device}/connect` with a WebSocket upgrade and its own bearer. A new connection replaces the old one. Never share a device ID across installations. Backoff starts at one second, doubles to 60 seconds plus jitter and resets after a stable connection. A handshake has 12 seconds. Pings every 30 seconds detect a missing pong. Reconnects do not replay any request.

The Worker emits one JSON frame containing `cid` (UUID), `expires` (Unix milliseconds), `role`, `op`, `data`, and when needed `requestType` or task `id`. The plugin returns `{cid,status,body}`. The object correlates by both socket and ID, ignores late replies and drops malformed peers. Incoming HTTP payloads are capped at 32 KiB, plugin frames at 64 KiB and replies at 512 KiB. Eight requests may be pending per installation. A blocked or slow client may lose a reply. Large screenshots, for example, can exceed the limit.

### Native dispatch

After `OBS_FRONTEND_EVENT_FINISHED_LOADING` a Qt timer probes API v3 and calls GetVersion. The discovered list determines support. The built-in module [constructs its API regardless of the listener setting](https://github.com/obsproject/obs-websocket/blob/920bef75e5f280ab8072e1b410ab75e7f4fd743d/src/obs-websocket.cpp) and [gates call_request on readiness](https://github.com/obsproject/obs-websocket/blob/920bef75e5f280ab8072e1b410ab75e7f4fd743d/src/WebSocketApi.cpp). ControlWire uses the v3 header's proc handler and response destructor. It passes raw JSON to the same call_request proc used by obs_websocket_call_request because obs_data_t cannot represent every JSON array.

OBS calls run serially on the frontend Qt thread. OBS's [UI task handler](https://github.com/obsproject/obs-studio/blob/31.1.1/frontend/OBSApp.cpp) uses [direct invocation on that thread](https://github.com/obsproject/obs-studio/blob/31.1.1/shared/qt/wrappers/qt-wrappers.hpp). Reentrant commands are rejected while executing. Mixer signals only set an atomic flag. The panel owns the socket and timers and is destroyed on frontend exit with a module-unload fallback. Expensive or modal operator commands can still block the UI and delay cues. Avoid them during services. Some OBS operations complete asynchronously after accepting a request.

## Controller endpoints

Paths below are relative to `/v1/devices/{device}`. Task and device identifiers use 1–64 ASCII letters, digits, underscores or hyphens.

| Method and path | Behavior |
| --- | --- |
| GET /status | Returns online false when disconnected. Online includes UTC clock, armed, stateHealthy and role-filtered availableRequests. |
| POST /obs/{requestType} | Body is the original OBS requestData object, or {}. Result includes requestStatus with result, code and optional comment plus responseData where available. |
| GET /tasks | Map of visible task IDs to current entries without history. |
| PUT /tasks/{id} | Create with the complete specification. Retry the exact same ID, role and payload safely after a lost reply. A conflicting or retired ID returns 409. |
| GET /tasks/{id} | Inspect spec, owner role, effective enabled flag, next UTC time and history. |
| PATCH /tasks/{id} | Replace the full spec. Omit enabled to preserve the effective state. An unchanged spec is a no-op. Use enable to explicitly rearm a disabled entry. |
| POST /tasks/{id}/enable or /disable | Recompute a future occurrence or clear next. An expired one-time date cannot be enabled. |
| POST /tasks/{id}/run | Execute an enabled future task immediately and record the result. Its scheduled occurrence remains. This call is non-idempotent. |
| DELETE /tasks/{id} | Remove the entry and history, permanently retiring the ID locally. |

A one-time task uses UTC with second precision. Here is a read-only example. Choose a future timestamp.

```json
{
  "schedule": {"at":"2030-01-06T01:48:00Z"},
  "deadlineSeconds": 10,
  "enabled": true,
  "steps": [{"requestType":"GetStreamStatus","requestData":{}}]
}
```

Weekly example with inclusive local end date. Weekdays are ISO 1 (Monday) through 7 (Sunday). Use an IANA zone supported by the host Qt installation. Omit until for no end date.

```json
{
  "schedule": {"weekday":7,"time":"14:48:00","zone":"Asia/Manila","until":"2030-12-31"},
  "steps": [{"requestType":"GetCurrentProgramScene"},{"requestType":"GetStreamStatus"}]
}
```

A nonexistent spring-forward wall time is skipped. A repeated fall-back time runs at the first instant only. The computed next instant is persisted in UTC. Future recurrence calculations use the current machine's zone rules. Keep the machine clock synchronized. A task can have 1–12 steps and at most 4096 bytes of compact JSON. There are 64 entries and 4096 retired IDs per installation. Retire completed tasks deliberately. At the retirement limit, disable tasks and plan an offline state migration before further deletion.

## Execution and failures

The plugin stores versioned tasks.json under the OBS module's configuration directory, independent of the active collection. One process holds a lock. Atomic QSaveFile replacement precedes acknowledgment. A malformed file, unsupported saved request, lock conflict or write failure disarms execution. Stop OBS and inspect the file and backups before repair. Restoring an old copy can reintroduce commands. Never discard the file as a routine fix.

A timer considers the earliest due item every 250 ms. The execution window is 15 seconds by default, configurable from 1 to 300 seconds. On restart a pending occurrence within that window remains eligible. Older occurrences are marked missed. An extended outage records one miss and advances weekly tasks straight to the next future time. One-time tasks finish disabled. Each claim advances the schedule and stores an unknown result before any step. A crash can lose an action but cannot replay a committed claim. The latest 12 records contain due, at, manual, result and per-step OBS codes when dispatched. A missed cue has no OBS call. A sequence stops on the first error, disarm or elapsed deadline. Successful earlier steps remain in effect. No conditional branches, arbitrary scripts or rollbacks are supported.

HTTP 200 for OBS means the request succeeded at the API level. HTTP 422 carries the OBS error or failed run event. Check status again to verify effects. A 401, 403, validation error, capacity rejection or offline 503 with `outcome=not_dispatched` indicates no action was sent to OBS. After dispatch, disconnect, replacement, lost state, excessive reply size or an eight-second timeout can yield `outcome=unknown`. Treat missing HTTP responses and ambiguous transport failures the same way. Inspect status, mute state or task history before deciding what to do. Never retry an unmute on reconnect. Use exactly the same PUT when reconciling creation.

## Trust and local control

* **Device** credentials only attach that installation. A stolen device token can impersonate OBS and receive commands. Rotate immediately.
* **Automation** may call GetVersion, GetStats, GetStreamStatus, StartStream, StopStream, GetSceneList, GetCurrentProgramScene, SetCurrentProgramScene, GetInputList, GetInputMute and SetInputMute. Both layers check request types including scheduled steps. Only automation-owned tasks are visible or manageable by this role. All automation credentials for one device share that role. They can affect any input or scene on it.
* **Operator** can access all roles' tasks and every supported OBS request, including sensitive settings and vendor calls. An operator edit of an automation task with a changed spec makes it operator-owned. Treat this optional bearer as full control over OBS. Do not give it to routine automation. Avoid saving secrets in tasks or sending raw responses to logs.

The gateway terminates TLS and is trusted to assert roles. Its runtime secret holds only SHA-256 digests of random 256-bit tokens. The plugin stores its own bearer in device.json with owner permissions where supported. This is plaintext and inherits host filesystem protections. Protect configuration files, logs and backups with the host's user permissions and disk encryption. Never expose an installer containing device.json.

Disarm is persistent and can only be lifted in OBS. It blocks remote OBS mutations, new or edited tasks, enables and run-now. Read-only routine calls, cancellation and disable remain available. A mute signal on a resolved input with a pending explicit SetInputMute(false) cue disarms all automation unless the mute was itself a scheduled step. Immediate controller mutes also trigger this safeguard. Review before rearming. Detection depends on the input being present and observed and does not cover external hardware controls, operator toggles for scheduled unmute, an already-issued request or time while OBS is closed. Use the local disarm control whenever someone takes over manually.

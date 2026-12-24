# Sunday rehearsal and service checklist

Use **Asia/Manila**, ISO weekday 7. Keep the encoder lead, the public broadcast time and the audio cue as separate decisions. The 30-second lead below is an illustration to calibrate with a private rehearsal. No audio time or input name is preselected.

| Service | Facebook public target | Example OBS StartStream with 30 s lead | UTC encoder cue |
| --- | --- | --- | --- |
| 10:00 | 09:50 | 09:49:30 | 01:49:30Z |
| 15:00 | 14:50 | 14:49:30 | 06:49:30Z |

1. Rehearse with a dedicated profile, collection, test input and local destination. Verify the destination with a trusted operator. Keep YouTube auto-start **off**. Never try a test stream against a public destination.
2. Before each service check GET status for online, armed, stateHealthy, UTC and required actions. POST GetStreamStatus and confirm outputActive is false. Check GetCurrentProgramScene, GetSceneList, GetInputList and GetInputMute against the agreed scene and input. Prefer the stable input UUID. Check OBS's active profile locally. A scheduled read cannot conditionally gate a later step.
3. Confirm the encoder lead with the operator. Subtract it from each Facebook target before building the schedule. For example the morning cue below is **disabled**. Use separate IDs for the two services, verify next after enabling and bound weekly schedules with until when appropriate. A controller can instead submit a single UTC occurrence after preflight for each service.

```json
{
  "schedule":{"weekday":7,"time":"09:49:30","zone":"Asia/Manila"},
  "enabled":false,
  "deadlineSeconds":10,
  "steps":[{"requestType":"StartStream"}]
}
```

4. Set an initial mute before booking an unmute. For ordered setup a task may use SetCurrentProgramScene with sceneName, then SetInputMute with inputName or inputUuid and inputMuted true. Check both step codes and the actual scene and mute state. Schedule the agreed audio cue separately with explicit inputMuted false, a short deadline and a verified target. Avoid toggles. A manual mute while an unmute is pending will disarm ControlWire.
5. Inspect GET tasks/{id} for the latest result and step codes. Verify outputActive, current scene and the specific input's inputMuted value through separate reads. A successful StartStream only confirms local request acceptance. **Botty** separately verifies Cloudflare ingest and actual Facebook and YouTube public broadcasts. Starting OBS does not publish either destination through ControlWire.
6. If the network fails, let the local operator take over. Disarm locally before changing plans. Check history and current state when the connection returns. Never replay a missed unmute or assume a timeout means nothing happened. End the service explicitly after operator confirmation and verify outputActive is false.

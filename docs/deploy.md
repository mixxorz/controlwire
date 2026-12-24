# Deploy through GitHub Actions

There is no automatic deployment on pushes, tags or pull requests. This guide assumes one account, a registered workers.dev subdomain and a Worker named `controlwire`. Check that name is unused or belongs to this project. Deployment replaces the code and the entire ControlWire grant registry.

## Credentials and approvals

1. Protect `main` in GitHub. In **Settings → Environments** create `production`, restrict deployment branches to **main only**, and require an independent reviewer where available. Check the commit, workflow and lockfile before approval. Keep these secrets exclusively in this environment.
2. In Cloudflare, scope an API token to the one intended account. For a first deployment that creates the Worker, grant **Workers product → Admin** temporarily. After creation revoke that token and use **Workers → individual Worker → controlwire → Editor** for updates and secrets. To avoid granting product Admin to CI, create the empty Worker in Cloudflare first and use the individual Editor token from the start. The Durable Object inherits the implementing Worker's permissions. Wrangler provisions the SQLite-backed Device namespace via the v1 migration. No separate database, zone, route or DNS permission is needed for this workers.dev setup. Do not give the deployment token to a controller.
3. Add GitHub environment secrets `CLOUDFLARE_API_TOKEN` and `CLOUDFLARE_ACCOUNT_ID`. The workflow uses the CLI pinned in the npm lockfile. Without grants the deployed gateway rejects every credential.
4. On a private terminal, run these commands in `gateway/` using Node 24. They work without npm install. Each prints a private bearer and one registry entry. Do not run them in CI, paste the private bearers into issues, or commit output.

```sh
npm run pair -- studio device
npm run pair -- studio automation
# Only for a trusted operator requiring unrestricted OBS requests
npm run pair -- studio operator
```

5. Store each bearer separately. The first goes into OBS, the second into the automation application's secret store. Only provision the optional operator if needed. Join just the generated registry entries in a JSON array and save it as the environment secret `CONTROLWIRE_GRANTS`. Use plain JSON with no enclosing shell quotes. A template follows. Replace the placeholders with 64 lowercase hex characters from each command.

```json
[
  {"device":"studio","role":"device","sha256":"<device digest>"},
  {"device":"studio","role":"automation","sha256":"<controller digest>"}
]
```

6. Once the workflow is on the default branch, open **Actions → Deploy ControlWire → Run workflow** on **main**. Approve the protected environment. Wrangler uploads the grant array as a Worker secret named `GRANTS` together with the version. No deployment secret is passed to the CI jobs, install or test steps. The address is normally `https://controlwire.<subdomain>.workers.dev`. Use the same hostname with `wss://` in OBS. Verify status and permissions with a rehearsal profile before enabling live cues.

## Rotation and recovery

Generate a fresh token, replace the relevant entry and run the workflow again. Removing an entry revokes that credential once the new version takes effect. A newly issued device token needs updating in OBS. An empty array (or absent grants secret) revokes all access. The Durable Object checks the attached device digest before dispatch. Commands already dispatched may still finish. Local schedules keep running after revocation. Disarm locally and review saved tasks if a controller was compromised. A rollback may restore older credentials, so deploy the desired registry with the reviewed code again. Preserve migration history across releases.

References: [GitHub Actions and Wrangler](https://developers.cloudflare.com/workers/ci-cd/external-cicd/github-actions/), [Worker roles, creation and deployment](https://developers.cloudflare.com/workers/authorization/workers/), [Durable Object permissions](https://developers.cloudflare.com/workers/authorization/durable-objects/) and [migrations](https://developers.cloudflare.com/durable-objects/reference/durable-objects-migrations/).

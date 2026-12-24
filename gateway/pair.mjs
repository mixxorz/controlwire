import { randomBytes, createHash } from "node:crypto";
const [, , device, role = "automation"] = process.argv;
if (
  !device ||
  !/^[a-zA-Z0-9_-]{1,64}$/.test(device) ||
  !["automation", "operator", "device"].includes(role)
)
  throw Error("Usage: npm run pair -- DEVICE [device|automation|operator]");
const token = randomBytes(32).toString("base64url");
console.log("Private bearer (store once):", token);
console.log(
  "Registry entry:",
  JSON.stringify({
    device,
    role,
    sha256: createHash("sha256").update(token).digest("hex"),
  }),
);

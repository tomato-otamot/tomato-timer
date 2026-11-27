# Stage 06 — Firebase pairing and device authentication

**What you can verify now:** a signed-in test user can start pairing and a
simulated Sauce Mode can finish it using its own P-256 private key. The server
commits one device link and one owner together. This run is local: no live
account, real device key, Wi-Fi password or production Firebase login needed.

## Run it on the Mac

1. If a Stage 05 Firestore **emulator** terminal is still running, press
   Ctrl+C in that terminal to release port 8080. You can leave the ESP32 off.
2. Open Terminal. With Node 22+ and Java 21 on PATH, run:

   ```sh
   cd /path/to/tomato-timer/backend
   npm ci
   npm test
   ```

3. Expect **9 tests passed, 0 failed**, followed by emulator shutdown.
   The command starts disposable Auth, Firestore and Functions emulators on
   loopback ports 9099, 8080 and 5001. The tests send HTTP requests with real
   emulator-issued ID tokens and independent simulated-device signatures.
   Expected permission-denied messages are negative security tests.
4. Optional firmware build: from `/path/to/tomato-timer` run
   `pio run`. Upload is unnecessary for the simulated-device test.

## API and trust boundary

In production the endpoint base is
`https://us-central1-tomato-69b63.cloudfunctions.net/pairingSessions`.
Only the local emulator uses HTTP. All requests are POST with JSON bodies.

| Operation | Authentication | Result |
| --- | --- | --- |
| `/` with `{deviceId}` | `Authorization: Bearer <Firebase ID token>`; verified UID, revocation and disabled-account check | 201 with `{sessionId, deviceId, ticket, expiresAt}`. Known unclaimed device and no existing account link required. |
| `/{sessionId}/complete` with `{ticket}` | `X-Tomato-Device` and `X-Tomato-Signature`, verified using the enrolled key | 200 with `{sessionId, deviceId, status:"completed"}` only after ownership commits. A Firebase user token cannot complete this operation. |
| `/{sessionId}/cancel` with `{}` | Session owner's Firebase ID token | 200 if cancelled, including repeated cancellation. |
| Expiry | Five-minute scheduled function, up to 100 due verifier docs per invocation | Marks sessions expired and removes private verifiers. Completion and cancellation enforce the deadline independently of scheduler delay. |

The 32-byte cryptographically random, base64url ticket is returned once; the
backend stores only its SHA-256 verifier in `pairingVerifiers/{sessionId}`.
The ticket is also the unpredictable one-use challenge. Sign the following
ASCII lines separated by LF, **without a trailing newline**, using ECDSA over
SHA-256. Encode the signature as hex of the 32-byte `r` followed by 32-byte `s`
(P1363). `ticketHash` is lowercase hex SHA-256 of the ticket **text**.

```text
tomato/pairing/complete/v1
<sessionId>
<deviceId>
<ticketHash>
```

The transaction verifies the board signature, session/device binding, ticket
hash, pending state and deadline, then invokes Stage 01's ownership helper.
It marks the session completed and deletes the verifier in the same commit.
A replay or losing concurrent claim cannot create another link. If a response
is lost, the owner-visible session document is authoritative. Fresh Wi-Fi or
factory reset does not change ownership or replace an enrolled key. Error
responses contain short codes, never a ticket, signature or raw exception.

## Device enrollment and production configuration

Enrollment is a trusted operator action, not a public endpoint. Obtain the
public ID and uncompressed SEC1 public key from the **physically held** board
over USB. The operator tool creates `devices/{deviceId}` and the server-only
`deviceCredentials/{deviceId}` together; it refuses overwrites. By default
`node scripts/enroll-device.cjs DEVICE_ID PUBLIC_SEC1_HEX` targets a running
`demo-tomato` Firestore emulator. The optional `--production` mode requires
trusted Google Application Default Credentials with Firestore write access.
Never enroll an unsolicited key supplied by a client. Existing claims or
conflicting keys require a separate recovery procedure.

Production rollout is separate: use the Stage 01 Firestore rules (default
deny on both private collections), enabled Auth providers, Firestore,
Functions v2 in `us-central1`, Node 22 runtime, Cloud Scheduler and appropriate
IAM/billing. The public HTTPS function must be callable at the infrastructure
layer; its handler authenticates each operation. Keep the scheduled worker
restricted to its scheduler identity. No deployment or enrollment was
performed against `tomato-69b63`.

## Files and verification

- `backend/src/functions.cjs`, `pairing.cjs`, `scripts/enroll-device.cjs`:
  HTTPS/scheduled functions, transactions and trusted enrollment.
- `backend/test/pairing.test.cjs`, `backend/package.json`, `package-lock.json`,
  `firebase.json`: local integration tests and runtime/emulator configuration.
  Added `firebase-functions` 7.4.0 and explicit `@google-cloud/firestore` 9.4.1.
- `device/src/identity.{h,cpp}`, `cloud_pairing.{h,cpp}`: sign with the
  existing board-local key and send completion directly to the fixed
  Functions host over verified HTTPS. No user refresh token, BLE signing
  endpoint, new embedded dependency, or automatic claim on boot. Stage 07
  will deliver the ticket and invoke this client after Wi-Fi setup.
- `docs/stage-05-wifi.md`: records the two physical checks not run.

**Automated backend result: 9/9 passed**, covering the Stage 01 regressions
and all ten Stage 06 cases, including both ownership races, replay, expiry,
cancellation and private-record access. The expiry worker logic was exercised
directly; production scheduler invocation, live deployment, on-board signatures
and an end-to-end claim from the physical ESP32 have not been tested. The
development board retains the Stage 03 NVS credential-storage limitations.

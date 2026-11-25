# Stage 01 — Firestore ownership foundation

## Stored documents

All IDs denote single document IDs, not paths. The Firebase Auth UID is the
account key. Timestamps below are Firestore timestamps set by trusted code.

| Path | Fields / meaning | Client access |
| --- | --- | --- |
| `users/{uid}` | Optional account metadata, e.g. `createdAt`. Firebase Auth remains the user identity; a profile need not exist to check a link. | Own document get only |
| `devices/{deviceId}` | Pre-enrolled identity: `ownerUid: null`, `ownership: "unclaimed"` initially. On claim: `ownerUid: uid`, `ownership: "paired"`, `linkedAt`. Optional `lastSeenAt` for authenticated device contact. No credentials here. | Paired owner get only |
| `userDeviceLinks/{uid}` | `deviceId`, `linkedAt`. Absence means no registered device. Same commit and timestamp as device ownership. | Own document get only, including missing |
| `pairingSessions/{sessionId}` | Owner-visible status: `userId`, `deviceId`, `status` (`pending`, `completed`, `cancelled`, `expired`), `createdAt`, `expiresAt`, and `endedAt` on transition to terminal status. | Requesting user get/listen by exact ID only |

All collection queries and client writes are denied. User-readable documents
must contain only display-safe fields: Firestore does not mask individual
fields. A later pairing service must keep ticket verifiers and credential
material outside these documents, with no client access.

**State interpretation:** Unclaimed and paired are persistent ownership states.
Provisioning is an active pending session, not an ownership grant. Online and
offline describe connectivity of an already paired device. A missing heartbeat
means unknown connectivity; a stale heartbeat does not remove ownership.
Heartbeat cadence and freshness threshold belong to the future device service.

## Trusted transaction

`backend/src/ownership.cjs` exports `assignDevice(tx, db, uid, deviceId)` for
server use inside an Admin SDK `db.runTransaction(...)`. It is not a network
endpoint or device authenticator. Reads of both keys precede all writes.
It rejects an existing link, a missing identity, or any identity that is not
explicitly unclaimed and ownerless. Conflicting transactions serialize or
retry; neither document can commit alone. For pairing completion, read and
check the session and verifier first, call this primitive, then mark the session
and ticket consumed in the **same** transaction. Never perform external side
effects in a retried transaction callback.

Admin SDK operations bypass rules: IAM and trusted server code are the write
boundary. All future ownership writers (including release/transfer) must
maintain both records atomically. This stage has no public writer, release
operation or enrollment endpoint.

## Pairing API contract (for Stage 06; endpoints not deployed)

HTTPS only. Server time is authoritative. Session IDs are opaque; knowing
one never authorizes completion. Ticket lifetime: five minutes.

| Operation | Caller and request | Success |
| --- | --- | --- |
| `POST /pairingSessions` | Firebase user ID token; body `{deviceId}`. Derive UID from verified token. Check account has no link and device is known and unclaimed. | `201 {sessionId, deviceId, ticket, expiresAt}`. Return a cryptographically random single-use ticket only in this response, store only its verifier privately, bound to session, UID and device. `expiresAt` is RFC 3339 UTC on the wire. Begin does not reserve ownership. |
| `POST /pairingSessions/{id}/complete` | Device-authenticated, replay-protected HTTPS request `{ticket}`. Derive device ID from verified device credentials; never accept a user token as device proof. | `200 {sessionId, deviceId, status:"completed"}` after the single atomic commit above. Verify binding, ticket, pending state and deadline before writing. |
| `POST /pairingSessions/{id}/cancel` | Firebase user ID token, empty body. UID must match session. | `200 {sessionId, status:"cancelled"}`; atomically transition pending to cancelled and invalidate verifier. Repeating cancellation of a cancelled session returns the same result. |
| Expire (internal scheduled operation) | Trusted worker scans due pending sessions and rechecks status/deadline in a transaction. No public expire endpoint. | Mark expired and invalidate verifier; repeated sweeps are no-ops. Completion rejects at `now >= expiresAt` even before a sweep. |

The app observes its session document for the authoritative outcome. Begin
may issue overlapping tickets; only one ownership assignment can succeed.
Complete, cancel and expire contend on the same session; only one terminal
transition wins. Consumed tickets are rejected even after a lost response.
Check session status rather than issuing a second ownership write.

Failures: `400` malformed request; `401` missing/invalid caller authentication;
`403` invalid ticket, device mismatch or replayed authentication proof;
`404` unknown identity/session or session not visible to the requesting user;
`409` ownership conflict or incompatible terminal state (including consumed
ticket); `410` expired ticket/session for an authorized caller. Responses and
logs must not echo credentials. Actual device authentication and proof format
are deliberately left to secure provisioning and Stage 06.

## Reproduce verification

**Result (2026-11-24): passed, 4/4 tests** on Firestore emulator 1.22.0.
The rules test covered owner, other-user and unauthenticated access. The
transaction tests rejected an unknown device and verified exactly one
consistent link/device pair after each of the two competing-claim scenarios.

From the repository’s `backend/` directory, with Node.js 22+ (tested with Node 24), npm and a
Java 21 runtime on `PATH`:

```sh
npm ci
npm test
```

The tests start the local Firestore emulator, load `../firestore.rules`, use
synthetic Auth contexts for client reads/writes and an Admin SDK connection
for trusted transactions, then stop the emulator. Use project `demo-tomato`;
no service account, Firebase login, production deploy, or physical device is
required. The CLI downloads the emulator on first run.

For manual inspection, start the emulator from the same directory:

```sh
npx firebase emulators:start --config ../firebase.json --only firestore --project demo-tomato
```
No Pixel or ESP32 acceptance test applies to this backend-only stage.

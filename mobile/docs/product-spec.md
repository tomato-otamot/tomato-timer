# Sauce Mode today: account creation, device setup and ownership

**Baseline: Stages 00–07, 25 November 2026.** A person can sign in on a Pixel, provision a physical ESP32 and claim it. The paired home shows Activities, Statistics and Settings; Settings shows the linked board ID. Activities and Statistics are placeholders, not stored data or charts. The board currently displays its setup QR and BLE connection status; touches produce raw coordinates, not timer commands.

**Three different actions:** *Sign up* creates a person’s Firebase Auth identity. *Enroll* records a board’s public key, without an owner. *Pair* links that person and that board. One account can own one board; one board can have one owner. A Wi-Fi connection, QR scan or BLE acknowledgement alone grants no ownership.

## Diagram brief — copy this document into ChatGPT

Generate **three labelled swimlane diagrams** using the numbered flows below:

- **A — Account registration and return (implemented).** Show both sign-in alternatives and the account-link lookup.
- **B — Device registration (implemented).** Show enrollment as a one-time inset, the saved-Wi-Fi shortcut, and the ownership transaction as one box. Put cancellation/expiry to the side. End at **Settings → Linked Sauce Mode**.
- **C — First Pomodoro upload after pairing (proposed, not deployed).** Use a dashed panel and the C1–C6 labels below. Show the board uploading without the Pixel nearby; the Pixel reads the result later.

Lanes: Person/operator, Pixel app, ESP32, Google/Firebase Auth, Cloud Functions, Firestore. Use the step IDs on arrows. Distinguish optical QR, USB, encrypted Bluetooth, Wi-Fi/HTTPS and server-side database operations in the legend. Use short button labels and collection paths; show placeholders, never actual credentials.

**Key legend for B and C:** Put **“Sign with board private key (P-256)”** *inside the ESP32 lane*; draw no outgoing private-key arrow. Draw **“Read enrolled public key”** from `deviceCredentials/{deviceId}` to the function, then **“Verify signature over the same message”** inside the function. Label the network arrow **“HTTPS: payload + signature”**. The public key verifies, not decrypts. TLS encrypts transport and authenticates the server to the board. A valid signature identifies the board; a separate authorization check decides whether it may perform the operation.

### A. Account registration and returning users

1. **A1 · Person → Pixel:** Open Sauce Mode. The app initializes Firebase and observes Firebase Auth state. A restored signed-in user goes straight to A4; otherwise the login screen appears. No board is needed.
2. **A2 · Google path:** Tap **Continue with Google**, choose an account. The Google sign-in SDK obtains a Google ID token. The app submits that credential to Firebase Auth (`signInWithCredential`) over the phone’s internet connection. Firebase establishes the app user on first sign-in or signs in the existing user. The Google token is not the Firebase ID token used later for pairing.
3. **A3 · Email alternative to A2:** Enter email and password; select **Create account** for a new account (`createUserWithEmailAndPassword`) or sign in to an existing account (`signInWithEmailAndPassword`). These are Firebase Auth SDK calls over the internet, not Sauce Mode Cloud Functions. Both paths yield a Firebase user with a stable `uid`. Neither creates a Firestore profile or device link.
4. **A4 · Pixel → Firestore:** With the signed-in user’s credentials, read exactly `userDeviceLinks/{uid}` from the server. **Present:** show Activities, Statistics and Settings. **Missing:** show **Set up your Sauce Mode**. **Read failed:** show an error and Retry, not an invitation to claim a board. No BLE or board-online check is required to open the paired home.

### B. Device registration

1. **B1 · ESP32 boot:** Derive `Tomato-<12 uppercase hex digits>` from the factory MAC. On first boot generate a P-256 signing key; on later boots reuse it from local nonvolatile storage (NVS). Generate a **new** 16-byte QR proof each boot, advertise the Sauce Mode BLE service and display the device ID and QR. The QR contains `tomato:v1:<deviceId>:<proof>`, not the signing key.
2. **B2 · One-time operator enrollment, before claim:** Read the ID and public key from the physically held board over **USB serial**. Run the trusted Mac enrollment script. Via the Admin SDK it creates `devices/{deviceId}` (unclaimed) and `deviceCredentials/{deviceId}` (public key) in one batch. It refuses overwrites. The private signing key stays on the ESP32. Normal reboots and new Wi-Fi settings do not repeat this step.
3. **B3 · Person → Pixel → ESP32:** From the unlinked home, tap **Set up your Sauce Mode**, scan the board’s QR with the camera, then **Connect securely**. The Pixel finds the matching advertised name and service. Over BLE `prov-session`, the two ends establish Espressif Security 2 using the QR proof. The Pixel requests the ID on encrypted `tomato-id` and checks it against the scanned ID. A stale proof or different ID fails here.
4. **B4 · Wi-Fi provisioning, encrypted BLE:** If needed, tap **Find Wi-Fi networks**. The **board**, not the Pixel, scans compatible nearby networks and returns names over `tomato-wifi`. Select a name or type a hidden SSID, enter the password, and tap **Send Wi-Fi settings**. The Pixel sends them to the ESP32 inside the verified BLE session. The board joins the router, obtains an IP via DHCP, and saves working settings in NVS. Neither SSID nor password is written to Firestore. **Saved-network shortcut:** the ESP32 can rejoin at boot; skip credential entry when it is already ready.
5. **B5 · ESP32 → internet, over Wi-Fi:** Wait for network time (SNTP) so certificates can be checked. Over verified TLS, `GET https://firestore.googleapis.com/v1/projects/tomato-69b63/databases/(default)/documents/userDeviceLinks/tomato-connectivity-probe`. This unauthenticated, read-only **reachability probe** accepts HTTP `200`, `401`, `403` or `404`. The Pixel polls status over encrypted BLE and shows **Firebase HTTPS reachable**. A `403` here is not a failed claim. There is no probe document to create.
6. **B6 · Person → Pixel → Functions:** Tap **Link Sauce Mode to my account**. Pixel sends HTTPS `POST /pairingSessions/`, `Authorization: Bearer <Firebase ID token>`, JSON `{deviceId}`. Base host: `us-central1-tomato-69b63.cloudfunctions.net`. The function verifies the token, derives the UID, and checks that the account has no link and the enrolled board is unclaimed.
7. **B7 · Functions ↔ Firestore → Pixel:** Create a pending `pairingSessions/{sid}` and private `pairingVerifiers/{sid}` together. Return HTTP `201 {sessionId, deviceId, ticket, expiresAt}`. The random single-use ticket lasts five minutes; only its SHA-256 hash is stored. **No ownership changes yet.**
8. **B8 · Pixel → ESP32, encrypted BLE:** Send the session ID and ticket on `tomato-wifi`. The board acknowledges **queued**, then a network worker handles signing and HTTPS. It does not receive the user’s Firebase ID token. The Pixel starts checking its own account-link document.
9. **B9 · ESP32 → Functions, Wi-Fi/HTTPS:** Sign `tomato/pairing/complete/v1`, session ID, device ID and lowercase SHA-256 hex of the ticket text, separated by newlines. Send `POST /pairingSessions/{sid}/complete`, headers `X-Tomato-Device` and `X-Tomato-Signature`, body `{ticket}`. The signature is ECDSA-P256/SHA-256, hex `r‖s`. The board verifies the Functions hostname and certificate before sending. This is a different host and request from B5.
10. **B10 · Functions → Firestore, one transaction:** Verify the signature against `deviceCredentials`, session/device binding, pending status, deadline, ticket hash and ownership constraints. Then **(a)** create `userDeviceLinks/{uid}`, **(b)** mark `devices/{deviceId}` paired with the same `linkedAt`, **(c)** mark the pairing session completed with `endedAt`, **(d)** delete its verifier. Only after commit does the board receive HTTP `200`. A competing claim cannot leave half a link.
11. **B11 · Firestore → Pixel → Person:** The Pixel polls `userDeviceLinks/{uid}` for up to about 45 seconds and shows success only after its `deviceId` matches the scanned Sauce Mode. Tap **Done**: home rereads the link. **Settings → Linked Sauce Mode** shows the ID, including after relaunch with the same account. The success signal is the server link, not BLE delivery or the board’s Wi-Fi probe.
12. **B12 · Failure branch:** If confirmation fails after a grant is issued, the app attempts authenticated `POST /pairingSessions/{sid}/cancel` with `{}`. A lost reply is ambiguous: return home and re-read the link before retrying. Cancellation cannot undo a completed claim. A scheduled function expires due pending sessions and removes their verifiers; completion rejects expired tickets even before cleanup. An offline board stays owned.

### C. After pairing: recording one Pomodoro (proposed, not deployed)

1. **C1 · Person → ESP32:** Start a timer. The board assigns a stable `workSessionId` and records the current `pairingEpoch`. On finish, queue the activity ID, start/end times and elapsed seconds locally until acknowledged. No BLE, phone login or pairing ticket needed. This design requires the board to learn its epoch during pairing; the current completion response does not supply it.
2. **C2 · ESP32, local signing:** Hash the exact upload body. Sign an agreed encoding of the operation `POST /workSessions`, protocol version, device ID, pairing epoch, work-session ID and body hash with the board’s private key. Unlike B9, this signature binds **timer data**, not a pairing ticket.
3. **C3 · ESP32 → Functions:** When online, verify the server certificate and hostname, then send the proposed HTTPS `POST /workSessions` with the payload, device ID and signature. The board does not write to Firestore directly.
4. **C4 · Functions ↔ Firestore:** Reconstruct the signed message and verify it with `deviceCredentials/{deviceId}.publicKey`. Separately check `devices/{deviceId}` is paired and the signed epoch is current. Derive `ownerUid` from that record, not the upload. Validate activity ownership and timing. Reject invalid signatures or a stale pairing **without writing**.
5. **C5 · Functions → Firestore → ESP32:** In a transaction that checks current ownership, create `users/{ownerUid}/workSessions/{workSessionId}` and acknowledge the board. If the reply is lost, retry the same ID and contents: acknowledge an identical record without counting twice; reject conflicting contents. Only clear the local queue on acknowledgement. An offline session from before unlinking must not be assigned to a new owner.
6. **C6 · Pixel → Firestore:** Later, the signed-in owner opens Activities or Statistics. With the proposed owner-only read rules, the app reads the saved work sessions for that user and date range. The chart counts the session once. No contact with the ESP32 is required for this read.

## Data dictionary — what exists today

| Store / document | Data and purpose | Who uses it |
|---|---|---|
| Firebase **Auth** user (not Firestore) | UID and sign-in provider identity; identifies the person across launches. | Auth establishes identity; Pixel uses a Firebase ID token for begin/cancel. |
| `users/{uid}` | Optional profile path reserved by rules. No profile document is required or created by registration. | Own-document get allowed. |
| `devices/{deviceId}` | At enrollment: `ownership:"unclaimed", ownerUid:null`. At claim: `ownership:"paired", ownerUid, linkedAt`. Authoritative board-side ownership record. | Trusted backend writes; paired owner can get it. Not an online indicator. |
| `deviceCredentials/{deviceId}` | `publicKey`: uncompressed SEC1 P-256 public key in hex. Allows signature verification without storing the board’s private key in the cloud. | Operator creates; backend reads; no client access. |
| `userDeviceLinks/{uid}` | `deviceId, linkedAt`. Account-side lookup used to route home without searching all devices. Both sides of the relationship are written together. | Trusted backend writes; user gets own document. |
| `pairingSessions/{sid}` | `userId, deviceId, status, createdAt, expiresAt`; `endedAt` at completion, cancellation or expiry. Tracks a registration attempt, **not time spent on an activity**. | Backend writes; requesting user may get own session by ID. |
| `pairingVerifiers/{sid}` | `hash, expiresAt`. Private proof that a presented ticket matches the issued ticket. Deleted at terminal transition. | Backend only. |
| Board NVS and RAM (not Firestore) | NVS: persistent signing key and last working Wi-Fi credentials. Per boot/attempt: QR proof, BLE state and pairing ticket. | Board uses these for reconnect, secure setup and proof of identity. |

Current Firestore rules deny client collection scans and writes. Server code uses IAM/Admin SDK. Future owner-scoped activity queries will need explicit new rules and tests. The existing backend has no activity catalog, work sessions, chart aggregates or heartbeat.

**Unlink and repeat a demo:** Settings → Unlink Sauce Mode → Unlink sends authenticated
`POST /pairingSessions/unlink` with `{deviceId}`. In one transaction, the backend
checks both ownership documents, deletes the owner's `userDeviceLinks` document,
clears `ownerUid` and `linkedAt`, marks the device `unclaimed`, and increments
its `pairingEpoch`. New private ticket verifiers capture that epoch; pending
tickets from before release can no longer complete. Credentials and historical
pairing sessions are retained. The phone refreshes its link and returns to setup.
No board reset or re-enrollment is needed. To pair again scan the current QR.

**Acceptance and limits:** A single physical Pixel/ESP32 completed B1–B11, including signed HTTPS completion and the linked Settings view. Backend emulator tests cover rejection, replay, expiry and competing claims. Wi-Fi loss during submission and router-without-internet recovery were not physically accepted. Sources: `lib/{main,device_link,registration,secure_ble}.dart`, `backend/src/{functions,pairing,ownership}.cjs`, `firestore.rules`, and `device/src/{main,secure_ble,wifi_setup,cloud_pairing}.cpp`. See the [next-stage proposal](development-roadmap.md).

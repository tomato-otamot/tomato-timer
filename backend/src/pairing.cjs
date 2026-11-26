const { createHash, createPublicKey, randomBytes, timingSafeEqual, verify } = require('node:crypto');
const { isDeepStrictEqual } = require('node:util');
const { Timestamp, FieldValue } = require('firebase-admin/firestore');
const { assignDevice } = require('./ownership.cjs');

const devicePattern = /^Tomato-[0-9A-F]{12}$/;
const sessionPattern = /^[A-Za-z0-9]{20}$/;
const ttlMs = 5 * 60_000;
const digest = ticket => createHash('sha256').update(ticket, 'ascii').digest();
const signedMessage = (sid, id, ticket) =>
  Buffer.from(`tomato/pairing/complete/v1\n${sid}\n${id}\n${digest(ticket).toString('hex')}`, 'ascii');

class PairingError extends Error {
  constructor(status, code) { super(code); this.status = status; this.code = code; }
}
function requireThat(ok, status, code) {
  if (!ok) throw new PairingError(status, code);
}
function validateDeviceRequest(id, now, signature) {
  requireThat(typeof id === 'string' && devicePattern.test(id) &&
    typeof signature === 'string' && /^[0-9a-f]{128}$/i.test(signature), 401, 'device-auth-required');
  requireThat(Number.isSafeInteger(now) && Math.abs(now * 1000 - Date.now()) <= 90000,
    400, 'invalid-device-time');
}

function validateEpoch(epoch) {
  requireThat(Number.isInteger(epoch) && epoch >= 0 && epoch <= 2147483647,
    400, 'invalid-pairing-epoch');
}

function validateFocusSession(id, body, now) {
  const { sessionId, activityId, activityNameAtStart, startedAt,
    actualFocusSeconds, plannedFocusSeconds, outcome } = body;
  requireThat(typeof sessionId === 'string' && /^[A-Fa-f0-9]{32}$/.test(sessionId) &&
    typeof activityId === 'string' && /^[A-Za-z0-9_-]{1,64}$/.test(activityId) &&
    typeof activityNameAtStart === 'string' && activityNameAtStart.length > 0 &&
    Buffer.byteLength(activityNameAtStart) <= 80 && !/[\x00-\x1f\x7f]/.test(activityNameAtStart) &&
    Number.isSafeInteger(startedAt) && startedAt >= 1704067200 &&
    Number.isInteger(plannedFocusSeconds) && plannedFocusSeconds >= 5 && plannedFocusSeconds <= 28800 &&
    Number.isInteger(actualFocusSeconds) && actualFocusSeconds >= 0 && actualFocusSeconds <= plannedFocusSeconds &&
    startedAt + actualFocusSeconds <= now + 90 &&
    outcome === (actualFocusSeconds === plannedFocusSeconds ? 'completed' : 'stopped'),
    400, 'invalid-focus-session');
  return { sessionId, fields: {
    deviceId: id, activityId, activityNameAtStart, actualFocusSeconds, plannedFocusSeconds, outcome,
    startedAt: Timestamp.fromMillis(startedAt * 1000),
    endedAt: Timestamp.fromMillis((startedAt + actualFocusSeconds) * 1000),
  } };
}

function validateTimer(id, body, now) {
  requireThat(body && Object.keys(body).every(key => ['state', 'startedAt', 'endsAt'].includes(key)) &&
    (body.state === 'stopped' || body.state === 'running'), 400, 'invalid-timer-state');
  if (body.state === 'stopped') {
    requireThat(Object.keys(body).length === 1, 400, 'invalid-timer-state');
    return { state: 'stopped', deviceId: id };
  }
  requireThat(Object.keys(body).length === 3 && Number.isSafeInteger(body.startedAt) &&
    Number.isSafeInteger(body.endsAt) && body.startedAt >= 1704067200 &&
    body.startedAt <= now + 90 && body.endsAt > now &&
    body.endsAt - body.startedAt >= 5 && body.endsAt - body.startedAt <= 28800,
  400, 'invalid-timer-state');
  return {
    state: 'running', deviceId: id,
    startedAt: Timestamp.fromMillis(body.startedAt * 1000),
    endsAt: Timestamp.fromMillis(body.endsAt * 1000),
  };
}

function validDuration(value) {
  return Number.isInteger(value) && value >= 5 && value <= 28800;
}

function validateActivities(body) {
  const { revision, activities } = body;
  const validId = value => typeof value === 'string' && /^[A-Za-z0-9_-]{1,32}$/.test(value);
  const ids = new Set();
  requireThat(validId(revision) && Array.isArray(activities) && activities.length <= 10 &&
    activities.every(activity => {
      if (!activity || !validId(activity.id) || ids.has(activity.id) ||
        typeof activity.name !== 'string' || activity.name.length === 0 ||
        Buffer.byteLength(activity.name) > 40 || /[\x00-\x1f\x7f]/.test(activity.name) ||
        !validDuration(activity.tomato_time) || !validDuration(activity.short_break) ||
        !validDuration(activity.long_break) || !Number.isInteger(activity.all_gold) ||
        activity.all_gold < 1 || activity.all_gold > 99) return false;
      ids.add(activity.id);
      return true;
    }), 400, 'invalid-activities');
  return { revision, activities: activities.map(({ id, name, tomato_time, short_break, all_gold, long_break }) =>
    ({ id, name, tomato_time, short_break, all_gold, long_break })) };
}

function publicKey(hex) {
  requireThat(typeof hex === 'string' && /^04[0-9a-f]{128}$/i.test(hex), 400, 'invalid-key');
  // id-ecPublicKey + prime256v1 SPKI prefix for an uncompressed SEC1 point.
  const der = Buffer.from(`3059301306072a8648ce3d020106082a8648ce3d030107034200${hex}`, 'hex');
  try { return createPublicKey({ key: der, format: 'der', type: 'spki' }); }
  catch { throw new PairingError(400, 'invalid-key'); }
}

// Trusted enrollment only. Never replace an existing credential, even after reset.
async function enroll(db, id, hex) {
  requireThat(devicePattern.test(id), 400, 'invalid-device-id');
  publicKey(hex);
  const batch = db.batch();
  batch.create(db.doc(`devices/${id}`), { ownership: 'unclaimed', ownerUid: null });
  batch.create(db.doc(`deviceCredentials/${id}`), { publicKey: hex });
  await batch.commit();
}

function pairing(db) {
  const sessions = db.collection('pairingSessions'), secrets = db.collection('pairingVerifiers');
  const end = (tx, ref, status) => {
    tx.update(ref, { status, endedAt: FieldValue.serverTimestamp() });
    tx.delete(secrets.doc(ref.id));
  };
  const browser = db.collection('browserPairings');
  async function uploadOwner(tx, id, epoch, now, signature, message) {
    requireThat(Math.abs(now * 1000 - Date.now()) <= 90000, 400, 'invalid-device-time');
    const [device, credential] = await tx.getAll(db.doc(`devices/${id}`),
      db.doc(`deviceCredentials/${id}`));
    requireThat(device.exists && credential.exists, 403, 'device-not-enrolled');
    requireThat(verify('sha256', message,
      { key: publicKey(credential.get('publicKey')), dsaEncoding: 'ieee-p1363' },
      Buffer.from(signature, 'hex')), 403, 'invalid-device-proof');
    const owner = device.get('ownerUid');
    requireThat(owner && device.get('ownership') === 'paired' && epoch === (device.get('pairingEpoch') ?? 0),
      409, 'device-link-changed');
    return owner;
  }
  function uploadMessage(operation, id, epoch, now, rawBody) {
    const hash = createHash('sha256').update(rawBody).digest('hex');
    return Buffer.from(`tomato/${operation}/v1\n${id}\n${epoch}\n${now}\n${hash}`, 'ascii');
  }
  return {
    async deviceStatus(id, now, signature) {
      validateDeviceRequest(id, now, signature);
      const [device, credential] = await db.getAll(db.doc(`devices/${id}`),
        db.doc(`deviceCredentials/${id}`));
      requireThat(device.exists && credential.exists, 403, 'device-not-enrolled');
      const message = Buffer.from(`tomato/device/status/v1\n${id}\n${now}`, 'ascii');
      requireThat(verify('sha256', message,
        { key: publicKey(credential.get('publicKey')), dsaEncoding: 'ieee-p1363' },
        Buffer.from(signature, 'hex')), 403, 'invalid-device-proof');
      const linked = device.get('ownership') === 'paired' && Boolean(device.get('ownerUid'));
      return { linked, epoch: device.get('pairingEpoch') ?? 0 };
    },
    async syncActivities(id, epoch, now, signature, rawBody, parsedBody) {
      validateDeviceRequest(id, now, signature);
      validateEpoch(epoch);
      const { revision, activities } = validateActivities(parsedBody);
      const message = uploadMessage('activities/sync', id, epoch, now, rawBody);
      await db.runTransaction(async tx => {
        const owner = await uploadOwner(tx, id, epoch, now, signature, message);
        const ref = db.doc(`users/${owner}/activitiesConfig/current`);
        const previous = await tx.get(ref);
        if (previous.get('deviceId') === id && previous.get('pairingEpoch') === epoch) {
          if (previous.get('revision') === revision) {
            requireThat(isDeepStrictEqual(previous.get('activities'), activities), 409, 'activity-revision-conflict');
            return;
          }
          requireThat(previous.get('syncedAtSeconds') < now, 409, 'activity-sync-stale');
        }
        tx.set(ref, { deviceId: id, revision, activities, pairingEpoch: epoch, syncedAtSeconds: now });
      });
    },
    async saveFocusSession(id, epoch, now, signature, rawBody, parsedBody) {
      validateDeviceRequest(id, now, signature);
      validateEpoch(epoch);
      const { sessionId, fields } = validateFocusSession(id, parsedBody, now);
      const message = uploadMessage('sessions/upload', id, epoch, now, rawBody);
      await db.runTransaction(async tx => {
        const owner = await uploadOwner(tx, id, epoch, now, signature, message);
        const ref = db.doc(`users/${owner}/sessions/${sessionId}`);
        const previous = await tx.get(ref);
        if (previous.exists) {
          const identical = Object.entries(fields).every(([key, value]) => {
            const saved = previous.get(key);
            return value instanceof Timestamp ? saved instanceof Timestamp && value.isEqual(saved) : value === saved;
          });
          requireThat(identical, 409, 'session-id-conflict');
          return;
        }
        tx.create(ref, fields);
      });
    },
    async updateTimer(id, epoch, now, signature, rawBody, parsedBody) {
      validateDeviceRequest(id, now, signature);
      validateEpoch(epoch);
      const fields = validateTimer(id, parsedBody, now);
      const message = uploadMessage('timer/state', id, epoch, now, rawBody);
      return db.runTransaction(async tx => {
        const owner = await uploadOwner(tx, id, epoch, now, signature, message);
        const ref = db.doc(`users/${owner}/timer/current`);
        const previous = await tx.get(ref);
        const unchanged = previous.exists && previous.get('deviceId') === id &&
          previous.get('pairingEpoch') === epoch && previous.get('state') === fields.state &&
          (fields.state === 'stopped' ||
            (previous.get('startedAt')?.isEqual(fields.startedAt) &&
             previous.get('endsAt')?.isEqual(fields.endsAt)));
        if (unchanged) return null;
        tx.set(ref, { ...fields, pairingEpoch: epoch, updatedAt: FieldValue.serverTimestamp() });
        return { owner };
      });
    },
    async browserDevice(id, hash, expiry, signature) {
      requireThat(typeof id === 'string' && devicePattern.test(id) &&
        typeof signature === 'string' && /^[0-9a-f]{128}$/i.test(signature), 401, 'device-auth-required');
      requireThat(typeof hash === 'string' && /^[0-9a-f]{64}$/.test(hash) &&
        Number.isSafeInteger(expiry), 400, 'invalid-browser-code');
      const ref = browser.doc(hash);
      return db.runTransaction(async tx => {
        const remaining = expiry * 1000 - Date.now();
        requireThat(remaining > 0 && remaining <= ttlMs + 30000, 410, 'session-expired');
        const [device, credential, entry] = await tx.getAll(
          db.doc(`devices/${id}`), db.doc(`deviceCredentials/${id}`), ref);
        const message = Buffer.from(`tomato/pairing/browser/v1\n${id}\n${hash}\n${expiry}`, 'ascii');
        requireThat(device.exists && credential.exists, 403, 'device-not-enrolled');
        requireThat(verify('sha256', message,
          { key: publicKey(credential.get('publicKey')), dsaEncoding: 'ieee-p1363' },
          Buffer.from(signature, 'hex')), 403, 'invalid-device-proof');
        const epoch = device.get('pairingEpoch') ?? 0;
        if (entry.exists) {
          requireThat(entry.get('deviceId') === id && entry.get('pairingEpoch') === epoch &&
            entry.get('expiresAt').toMillis() === expiry * 1000, 409, 'session-closed');
          const owner = entry.get('ownerUid');
          if (owner) {
            requireThat(device.get('ownerUid') === owner && device.get('ownership') === 'paired',
              409, 'session-closed');
            return 'linked';
          }
        }
        requireThat(device.get('ownerUid') === null && device.get('ownership') === 'unclaimed',
          409, 'device-unavailable');
        if (!entry.exists) {
          tx.create(ref, { deviceId: id, pairingEpoch: epoch, expiresAt: Timestamp.fromMillis(expiry * 1000) });
        }
        return 'pending';
      });
    },
    async browserClaim(uid, id, code) {
      requireThat(typeof id === 'string' && devicePattern.test(id) &&
        typeof code === 'string' && /^[0-9A-F]{32}$/.test(code), 400, 'invalid-browser-code');
      const ref = browser.doc(digest(code).toString('hex'));
      await db.runTransaction(async tx => {
        const [entry, device] = await tx.getAll(ref, db.doc(`devices/${id}`));
        requireThat(entry.exists && device.exists && entry.get('deviceId') === id &&
          entry.get('expiresAt').toMillis() > Date.now(), 410, 'session-expired');
        requireThat(entry.get('pairingEpoch') === (device.get('pairingEpoch') ?? 0),
          409, 'session-closed');
        const owner = entry.get('ownerUid');
        if (owner) {
          requireThat(owner === uid && device.get('ownerUid') === uid &&
            device.get('ownership') === 'paired', 409, 'session-closed');
          return;
        }
        try { await assignDevice(tx, db, uid, id); }
        catch (error) {
          if (['user-already-linked', 'device-unavailable'].includes(error.code)) {
            throw new PairingError(409, error.code);
          }
          throw error;
        }
        tx.update(ref, { ownerUid: uid });
      });
      return { deviceId: id, status: 'linked' };
    },
    async unlink(uid, id) {
      requireThat(typeof id === 'string' && devicePattern.test(id), 400, 'invalid-device-id');
      await db.runTransaction(async tx => {
        const [link, dev] = await tx.getAll(db.doc(`userDeviceLinks/${uid}`), db.doc(`devices/${id}`));
        requireThat(link.exists && link.get('deviceId') === id && dev.exists &&
          dev.get('ownerUid') === uid && dev.get('ownership') === 'paired', 409, 'link-mismatch');
        const nextEpoch = (dev.get('pairingEpoch') ?? 0) + 1;
        tx.delete(link.ref);
        tx.update(dev.ref, { ownerUid: null, ownership: 'unclaimed', linkedAt: FieldValue.delete(),
          pairingEpoch: nextEpoch });
        tx.set(db.doc(`users/${uid}/timer/current`), {
          deviceId: id, pairingEpoch: nextEpoch, state: 'stopped', updatedAt: FieldValue.serverTimestamp(),
        });
      });
      return { deviceId: id, status: 'unlinked' };
    },
    async begin(uid, id) {
      requireThat(typeof id === 'string' && devicePattern.test(id), 400, 'invalid-device-id');
      const ref = sessions.doc(), ticket = randomBytes(32).toString('base64url');
      const expiresAt = await db.runTransaction(async tx => {
        const [link, dev, cred] = await tx.getAll(db.doc(`userDeviceLinks/${uid}`),
          db.doc(`devices/${id}`), db.doc(`deviceCredentials/${id}`));
        requireThat(!link.exists, 409, 'user-already-linked');
        requireThat(dev.exists && cred.exists, 404, 'unknown-device');
        requireThat(dev.get('ownership') === 'unclaimed' && dev.get('ownerUid') === null,
          409, 'device-unavailable');
        const deadline = Timestamp.fromMillis(Date.now() + ttlMs);
        tx.create(ref, { userId: uid, deviceId: id, status: 'pending',
          createdAt: FieldValue.serverTimestamp(), expiresAt: deadline });
        tx.create(secrets.doc(ref.id), { hash: digest(ticket).toString('hex'), expiresAt: deadline,
          pairingEpoch: dev.get('pairingEpoch') ?? 0 });
        return deadline;
      });
      return { sessionId: ref.id, deviceId: id, ticket, expiresAt: expiresAt.toDate().toISOString() };
    },
    async complete(sid, id, ticket, signature) {
      requireThat(typeof id === 'string' && devicePattern.test(id) &&
        typeof signature === 'string' && /^[0-9a-f]{128}$/i.test(signature), 401, 'device-auth-required');
      requireThat(typeof ticket === 'string' && /^[\w-]{43}$/.test(ticket), 400, 'invalid-ticket-format');
      const ref = sessions.doc(sid);
      // Each transaction retry rechecks the key, deadlines, ticket and ownership.
      const status = await db.runTransaction(async tx => {
        const [cred, session, verifier] = await tx.getAll(db.doc(`deviceCredentials/${id}`), ref, secrets.doc(sid));
        requireThat(cred.exists && verify('sha256', signedMessage(sid, id, ticket),
          { key: publicKey(cred.get('publicKey')), dsaEncoding: 'ieee-p1363' }, Buffer.from(signature, 'hex')),
        403, 'invalid-device-proof');
        requireThat(session.exists, 404, 'unknown-session');
        requireThat(session.get('deviceId') === id, 403, 'device-mismatch');
        if (session.get('status') === 'expired') return 'expired';
        requireThat(session.get('status') === 'pending', 409, 'session-closed');
        if (Date.now() >= session.get('expiresAt').toMillis()) {
          end(tx, ref, 'expired'); return 'expired';
        }
        requireThat(verifier.exists && timingSafeEqual(digest(ticket),
          Buffer.from(verifier.get('hash'), 'hex')), 403, 'invalid-ticket');
        const dev = await tx.get(db.doc(`devices/${id}`));
        requireThat(dev.exists && (dev.get('pairingEpoch') ?? 0) ===
          (verifier.get('pairingEpoch') ?? 0), 409, 'session-closed');
        try { await assignDevice(tx, db, session.get('userId'), id); }
        catch (e) {
          if (['user-already-linked', 'device-unavailable'].includes(e.code)) throw new PairingError(409, e.code);
          throw e;
        }
        end(tx, ref, 'completed');
        return 'completed';
      });
      requireThat(status !== 'expired', 410, 'session-expired');
      return { sessionId: sid, deviceId: id, status };
    },
    async cancel(uid, sid) {
      const ref = sessions.doc(sid);
      const status = await db.runTransaction(async tx => {
        const s = await tx.get(ref);
        requireThat(s.exists && s.get('userId') === uid, 404, 'unknown-session');
        const old = s.get('status');
        if (old === 'cancelled' || old === 'expired') return old;
        requireThat(old === 'pending', 409, 'session-closed');
        const next = Date.now() >= s.get('expiresAt').toMillis() ? 'expired' : 'cancelled';
        end(tx, ref, next);
        return next;
      });
      requireThat(status !== 'expired', 410, 'session-expired');
      return { sessionId: sid, status };
    },
    async expire() {
      const oldCodes = await browser.where('expiresAt', '<=', Timestamp.now()).limit(100).get();
      if (!oldCodes.empty) {
        const batch = db.batch();
        for (const doc of oldCodes.docs) batch.delete(doc.ref);
        await batch.commit();
      }
      // Only live sessions have verifier documents. Single-field index, bounded work.
      const due = await secrets.where('expiresAt', '<=', Timestamp.now()).limit(100).get();
      for (const doc of due.docs) {
        const ref = sessions.doc(doc.id);
        await db.runTransaction(async tx => {
          const s = await tx.get(ref);
          if (s.exists && s.get('status') === 'pending' && Date.now() >= s.get('expiresAt').toMillis()) {
            end(tx, ref, 'expired');
          }
        });
      }
    },
  };
}

module.exports = { pairing, enroll, PairingError, sessionPattern };

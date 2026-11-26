const { onRequest } = require('firebase-functions/v2/https');
const { onSchedule } = require('firebase-functions/v2/scheduler');
const { onDocumentWritten } = require('firebase-functions/v2/firestore');
const { initializeApp } = require('firebase-admin/app');
const { getAuth } = require('firebase-admin/auth');
const { getFirestore } = require('firebase-admin/firestore');
const { getMessaging } = require('firebase-admin/messaging');
const { pairing, PairingError, sessionPattern } = require('./pairing.cjs');

initializeApp();
async function user(req) {
  const token = /^Bearer (\S+)$/.exec(req.get('authorization') || '');
  if (token) {
    try { return (await getAuth().verifyIdToken(token[1], true)).uid; }
    catch { /* Do not log tokens or SDK error payloads. */ }
  }
  throw new PairingError(401, 'user-auth-required');
}

exports.pairingSessions = onRequest({ region: 'us-central1' }, async (req, res) => {
  res.set('Cache-Control', 'no-store');
  try {
    if (req.method !== 'POST') throw new PairingError(405, 'post-required');
    const bodyLimit = req.path === '/device/activities' ? 2304 : 2048;
    if (!req.is('application/json') || !req.body || typeof req.body !== 'object' ||
        Array.isArray(req.body) || req.rawBody.length > bodyLimit) throw new PairingError(400, 'invalid-body');
    const api = pairing(getFirestore());
    if (req.path === '/device/status') {
      const { linked, epoch } = await api.deviceStatus(req.get('X-Tomato-Device'), req.body.now,
        req.get('X-Tomato-Signature'));
      if (linked) res.set('X-Tomato-Pairing-Epoch', String(epoch));
      res.status(linked ? 200 : 204).end();
      return;
    }
    if (req.path === '/device/activities' || req.path === '/device/sessions' ||
        req.path === '/device/timer') {
      const parseHeader = value => typeof value === 'string' && /^[0-9]{1,12}$/.test(value) ? Number(value) : NaN;
      const upload = req.path === '/device/activities' ? api.syncActivities :
        req.path === '/device/sessions' ? api.saveFocusSession : api.updateTimer;
      await upload(req.get('X-Tomato-Device'),
        parseHeader(req.get('X-Tomato-Pairing-Epoch')), parseHeader(req.get('X-Tomato-Time')),
        req.get('X-Tomato-Signature'), req.rawBody, req.body);
      res.status(204).end();
      return;
    }
    if (req.path === '/browser/device') {
      const status = await api.browserDevice(req.get('X-Tomato-Device'), req.body.hash,
        req.body.expiresAt, req.get('X-Tomato-Signature'));
      res.status(status === 'linked' ? 200 : 202).json({ status });
      return;
    }
    if (req.path === '/api/browser-pairing') {
      res.json(await api.browserClaim(await user(req), req.body.deviceId, req.body.code));
      return;
    }
    if (req.path === '/unlink') {
      res.json(await api.unlink(await user(req), req.body.deviceId));
      return;
    }
    if (req.path === '/') {
      res.status(201).json(await api.begin(await user(req), req.body.deviceId));
      return;
    }
    const [, sid, operation, extra] = req.path.split('/');
    if (!sessionPattern.test(sid) || extra !== undefined) throw new PairingError(404, 'not-found');
    if (operation === 'complete') {
      res.json(await api.complete(sid, req.get('X-Tomato-Device'), req.body.ticket, req.get('X-Tomato-Signature')));
    } else if (operation === 'cancel') {
      res.json(await api.cancel(await user(req), sid));
    } else throw new PairingError(404, 'not-found');
  } catch (e) {
    res.status(e instanceof PairingError ? e.status : 500)
      .json({ error: e instanceof PairingError ? e.code : 'internal' });
  }
});

exports.expirePairingSessions = onSchedule('every 5 minutes', () => pairing(getFirestore()).expire());

exports.notifyTimerState = onDocumentWritten({
  region: 'us-central1',
  document: 'users/{uid}/timer/current',
}, async event => {
  if (!event.data?.after.exists) return;
  const tokens = await getFirestore().collection(`users/${event.params.uid}/fcmTokens`).get();
  if (tokens.empty) return;
  const invalid = [];
  for (let offset = 0; offset < tokens.size; offset += 500) {
    const documents = tokens.docs.slice(offset, offset + 500);
    const response = await getMessaging().sendEachForMulticast({
      tokens: documents.map(doc => doc.get('token')),
      data: { type: 'timer-state-changed' },
      android: { priority: 'high' },
    });
    response.responses.forEach((message, index) => {
      if (['messaging/invalid-registration-token', 'messaging/registration-token-not-registered']
        .includes(message.error?.code)) invalid.push(documents[index].ref.delete());
    });
  }
  await Promise.all(invalid);
});

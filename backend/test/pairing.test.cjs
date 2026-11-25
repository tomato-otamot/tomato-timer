const { before, after, test } = require('node:test');
const assert = require('node:assert/strict');
const { generateKeyPairSync, createHash, sign, randomBytes } = require('node:crypto');
const { initializeApp, deleteApp } = require('firebase-admin/app');
const { getFirestore, Timestamp } = require('firebase-admin/firestore');
const { enroll, pairing } = require('../src/pairing.cjs');
const { initializeTestEnvironment, assertFails, assertSucceeds } = require('@firebase/rules-unit-testing');
const { getDoc, doc, setDoc } = require('firebase/firestore');

const projectId = 'demo-tomato';
const url = `http://127.0.0.1:5001/${projectId}/us-central1/pairingSessions`;
let app, db, env;
before(async () => {
  assert.equal(process.env.FIRESTORE_EMULATOR_HOST, '127.0.0.1:8080');
  assert.equal(process.env.FIREBASE_AUTH_EMULATOR_HOST, '127.0.0.1:9099');
  app = initializeApp({ projectId });
  db = getFirestore(app);
  env = await initializeTestEnvironment({ projectId });
  await env.clearFirestore();
});
after(async () => { if (env) await env.cleanup(); if (app) await deleteApp(app); });

async function user() {
  const r = await fetch('http://127.0.0.1:9099/identitytoolkit.googleapis.com/v1/accounts:signUp?key=test', {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{"returnSecureToken":true}',
  });
  assert.equal(r.status, 200);
  const { idToken, localId } = await r.json();
  return { headers: { Authorization: `Bearer ${idToken}` }, uid: localId };
}
async function board(register = true) {
  const id = `Tomato-${randomBytes(6).toString('hex').toUpperCase()}`;
  const { publicKey, privateKey } = generateKeyPairSync('ec', { namedCurve: 'prime256v1' });
  const key = publicKey.export({ format: 'der', type: 'spki' }).subarray(-65).toString('hex');
  if (register) await enroll(db, id, key);
  return { id, privateKey, key };
}
async function post(path, body, headers = {}) {
  const res = await fetch(url + path, { method: 'POST', headers: { 'Content-Type': 'application/json', ...headers },
    body: JSON.stringify(body) });
  return { status: res.status, data: await res.json() };
}
const begin = (u, b) => post('/', { deviceId: b.id }, u.headers);
async function start(u,b) {
  const r = await begin(u,b);
  assert.equal(r.status, 201, JSON.stringify(r.data.error));
  return r.data;
}
function proof(b, s) {
  // Independent simulated-device encoding; no server signing helpers.
  const hash = createHash('sha256').update(s.ticket).digest('hex');
  const message = ['tomato/pairing/complete/v1', s.sessionId, b.id, hash].join('\n');
  return { 'X-Tomato-Device': b.id, 'X-Tomato-Signature': sign('sha256', Buffer.from(message),
    { key: b.privateKey, dsaEncoding: 'ieee-p1363' }).toString('hex') };
}
const complete = (s, headers) => post(`/${s.sessionId}/complete`, { ticket: s.ticket }, headers);
test('owner can unlink and pair again; outsiders and stale pending grants cannot change ownership', async () => {
  const u = await user(), other = await user(), b = await board();
  const stale = await start(other,b), first = await start(u,b);
  assert.equal((await complete(first, proof(b,first))).status,200);
  const unlink = headers => post('/unlink',{deviceId:b.id},headers);
  assert.equal((await unlink({})).status,401);
  assert.equal((await unlink(other.headers)).status,409);
  assert.equal((await unlink(u.headers)).data.status,'unlinked');
  assert.equal((await db.doc(`userDeviceLinks/${u.uid}`).get()).exists,false);
  assert.equal((await db.doc(`devices/${b.id}`).get()).get('ownerUid'),null);
  assert.equal((await complete(stale,proof(b,stale))).status,409);
  const next = await start(u,b);
  assert.equal((await complete(next,proof(b,next))).status,200);
});
test('real emulator tokens, private verifier, atomic completion, replay and linked-user rejection', async () => {
  const u = await user(), b = await board();
  for (const headers of [{}, { Authorization: 'Bearer forged' }]) {
    assert.equal((await post('/', {deviceId:b.id}, headers)).status, 401);
  }
  const s = await start(u,b);
  const client = env.authenticatedContext(u.uid).firestore();
  await assertFails(getDoc(doc(client, `pairingVerifiers/${s.sessionId}`)));
  await assertFails(getDoc(doc(client, `deviceCredentials/${b.id}`)));
  assert.ok(!JSON.stringify((await getDoc(doc(client, `pairingSessions/${s.sessionId}`))).data()).includes(s.ticket));
  assert.equal((await complete(s,u.headers)).status, 401);
  const signed = proof(b,s);
  assert.equal((await complete(s,signed)).data.status, 'completed');
  assert.equal((await complete(s,signed)).status, 409);
  assert.equal((await begin(u,await board())).status, 409);
  assert.equal((await db.doc(`devices/${b.id}`).get()).get('ownerUid'), u.uid);
  assert.equal((await db.doc(`userDeviceLinks/${u.uid}`).get()).get('deviceId'), b.id);
  assert.equal((await db.doc(`pairingVerifiers/${s.sessionId}`).get()).exists, false);
});
test('unknown device, wrong signing key, wrong board and wrong ticket leave ownership untouched', async () => {
  const u = await user(), b = await board(), other = await board(), unknown = await board(false);
  assert.equal((await begin(u,unknown)).status, 404);
  const s = await start(u,b);
  for (const invalid of [unknown, other, { ...other, id: b.id }]) {
    assert.equal((await complete(s,proof(invalid,s))).status, 403);
  }
  const wrong = {...s, ticket: randomBytes(32).toString('base64url')};
  assert.equal((await complete(wrong,proof(b,wrong))).status, 403);
  assert.equal((await db.doc(`userDeviceLinks/${u.uid}`).get()).exists, false);
});
test('cancel and expiration cannot be followed by completion, including before expiry sweep', async () => {
  const u = await user(), b = await board(), other = await user();
  const s = await start(u,b);
  const cancel = who => post(`/${s.sessionId}/cancel`, {}, who.headers);
  assert.equal((await cancel(other)).status,404);
  assert.equal((await cancel(u)).data.status,'cancelled');
  assert.equal((await cancel(u)).data.status,'cancelled');
  assert.equal((await complete(s,proof(b,s))).status,409);
  for (const sweep of [false,true]) {
    const old = await start(u,b);
    for (const name of ['pairingSessions','pairingVerifiers']) {
      await db.doc(`${name}/${old.sessionId}`).update({expiresAt:Timestamp.fromMillis(Date.now()-1)});
    }
    if (sweep) await pairing(db).expire();
    assert.equal((await complete(old,proof(b,old))).status,410);
    assert.equal((await db.doc(`pairingSessions/${old.sessionId}`).get()).get('status'),'expired');
    assert.equal((await db.doc(`pairingVerifiers/${old.sessionId}`).get()).exists,false);
  }
});
for (const sameUser of [true,false]) {
  test(`competing signed HTTP completions for ${sameUser ? 'one user' : 'one board'}`, async () => {
    const u = await user(), b = await board();
    const users = [u, sameUser ? u : await user()], boards = [b, sameUser ? await board() : b];
    const sessions = await Promise.all(users.map((v,i) => start(v,boards[i])));
    const results = await Promise.all(sessions.map((s,i) => complete(s,proof(boards[i],s))));
    assert.deepEqual(results.map(r=>r.status).sort(),[200,409]);
    const i = results.findIndex(r=>r.status===200), loser = 1-i;
    assert.equal((await db.doc(`devices/${boards[i].id}`).get()).get('ownerUid'),users[i].uid);
    assert.equal((await db.doc(`userDeviceLinks/${users[i].uid}`).get()).get('deviceId'),boards[i].id);
    assert.equal((await db.doc(`pairingSessions/${sessions[loser].sessionId}`).get()).get('status'),'pending');
    if (sameUser) assert.equal((await db.doc(`devices/${boards[loser].id}`).get()).get('ownerUid'),null);
    else assert.equal((await db.doc(`userDeviceLinks/${users[loser].uid}`).get()).exists,false);
  });
}

test('browser QR links the same account record and is invalidated by unlinking', async () => {
  const u = await user(), other = await user(), b = await board(false);
  const code = randomBytes(16).toString('hex').toUpperCase();
  const hash = createHash('sha256').update(code, 'ascii').digest('hex');
  const expiresAt = Math.floor(Date.now() / 1000) + 300;
  const message = ['tomato/pairing/browser/v1', b.id, hash, expiresAt].join('\n');
  const headers = {
    'X-Tomato-Device': b.id,
    'X-Tomato-Signature': sign('sha256', Buffer.from(message),
      { key: b.privateKey, dsaEncoding: 'ieee-p1363' }).toString('hex'),
  };
  const device = (body = { hash, expiresAt }) => post('/browser/device', body, headers);
  const linkStatus = now => fetch(url + '/device/status', {
    method: 'POST',
    headers: {
      'Content-Type': 'application/json',
      'X-Tomato-Device': b.id,
      'X-Tomato-Signature': sign('sha256', Buffer.from(['tomato/device/status/v1', b.id, now].join('\n')),
        { key: b.privateKey, dsaEncoding: 'ieee-p1363' }).toString('hex'),
    },
    body: JSON.stringify({ now }),
  });
  const now = () => Math.floor(Date.now() / 1000);
  const claim = (auth, secret = code) => post('/api/browser-pairing', { deviceId: b.id, code: secret }, auth);
  assert.equal((await claim(u.headers)).status, 410);
  assert.deepEqual(await device(), { status: 403, data: { error: 'device-not-enrolled' } });
  await enroll(db, b.id, b.key);
  assert.equal((await linkStatus(now())).status, 204);
  assert.equal((await linkStatus(now() - 91)).status, 400);
  assert.deepEqual(await device({ hash, expiresAt: expiresAt - 1 }),
    { status: 403, data: { error: 'invalid-device-proof' } });
  assert.equal((await device()).status, 202);
  assert.equal((await claim({})).status, 401);
  assert.equal((await claim(other.headers, '0'.repeat(32))).status, 410);
  assert.equal((await claim(u.headers)).status, 200);
  assert.deepEqual((await claim(u.headers)).data, { deviceId: b.id, status: 'linked' });
  assert.equal((await device()).status, 200);
  assert.equal((await linkStatus(now())).status, 200);
  assert.equal((await claim(other.headers)).status, 409);
  assert.equal((await db.doc(`userDeviceLinks/${u.uid}`).get()).get('deviceId'), b.id);
  assert.equal((await begin(u, b)).status, 409);
  const ownerDb = env.authenticatedContext(u.uid).firestore();
  await assertFails(getDoc(doc(ownerDb, 'browserPairings', hash)));
  assert.equal((await post('/unlink', { deviceId: b.id }, u.headers)).status, 200);
  assert.equal((await linkStatus(now())).status, 204);
  assert.equal((await device()).status, 409);
  assert.equal((await claim(u.headers)).status, 409);
});

test('signed activity sync updates only the current pairing and rejects stale revisions', async () => {
  const owner = await user(), other = await user(), b = await board();
  const grant = await start(owner, b);
  assert.equal((await complete(grant, proof(b, grant))).status, 200);
  const first = { revision: 'v1', activities: [{ id: 'work', name: 'Work', seconds: 1500 }] };
  const second = { revision: 'v2', activities: [{ id: 'arts', name: 'Arts', seconds: 2400 }] };
  const now = Math.floor(Date.now() / 1000) - 2;
  const send = (body, epoch, time, signed = body, device = b) => {
    const hash = createHash('sha256').update(JSON.stringify(signed)).digest('hex');
    const message = ['tomato/activities/sync/v1', device.id, epoch, time, hash].join('\n');
    return fetch(url + '/device/activities', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'X-Tomato-Device': device.id,
        'X-Tomato-Pairing-Epoch': String(epoch),
        'X-Tomato-Time': String(time),
        'X-Tomato-Signature': sign('sha256', Buffer.from(message),
          { key: device.privateKey, dsaEncoding: 'ieee-p1363' }).toString('hex'),
      },
      body: JSON.stringify(body),
    });
  };
  assert.equal((await send(first, 0, now)).status, 204);
  assert.equal((await send(second, 0, now + 1, first)).status, 403);
  assert.equal((await send(second, 0, now + 1)).status, 204);
  assert.equal((await send(second, 0, now + 1)).status, 204);
  assert.equal((await send(first, 0, now)).status, 409);
  const settings = uid => db.doc(`users/${uid}/activitiesConfig/current`).get();
  assert.deepEqual((await settings(owner.uid)).get('activities'), second.activities);
  assert.equal((await db.doc(`users/${owner.uid}/devices/${b.id}/settings/activities`).get()).exists, false);
  const configPath = ['users', owner.uid, 'activitiesConfig', 'current'];
  const ownerDb = env.authenticatedContext(owner.uid).firestore();
  const otherDb = env.authenticatedContext(other.uid).firestore();
  await assertSucceeds(getDoc(doc(ownerDb, ...configPath)));
  await assertFails(getDoc(doc(otherDb, ...configPath)));
  await assertFails(setDoc(doc(ownerDb, ...configPath), first));
  assert.equal((await post('/unlink', { deviceId: b.id }, owner.headers)).status, 200);
  const replacement = await board();
  const replacementGrant = await start(owner, replacement);
  assert.equal((await complete(replacementGrant, proof(replacement, replacementGrant))).status, 200);
  const replacementConfig = { ...first, revision: second.revision };
  assert.equal((await send(replacementConfig, 0, now + 2, replacementConfig, replacement)).status, 204);
  assert.equal((await settings(owner.uid)).get('deviceId'), replacement.id);
  assert.deepEqual((await settings(owner.uid)).get('activities'), first.activities);
  const next = await start(other, b);
  assert.equal((await complete(next, proof(b, next))).status, 200);
  assert.equal((await send(first, 0, now + 2)).status, 409);
  assert.equal((await settings(other.uid)).exists, false);
  assert.equal((await send(first, 1, now + 2)).status, 204);
  assert.deepEqual((await settings(other.uid)).get('activities'), first.activities);
});

test('focus-session retries preserve history and never follow the board to a new owner', async () => {
  const owner = await user(), other = await user(), b = await board();
  const grant = await start(owner, b);
  assert.equal((await complete(grant, proof(b, grant))).status, 200);

  const now = Math.floor(Date.now() / 1000);
  const record = {
    sessionId: randomBytes(16).toString('hex').toUpperCase(),
    activityId: 'custom',
    activityNameAtStart: '10-second test',
    startedAt: now - 20,
    actualFocusSeconds: 10,
    plannedFocusSeconds: 10,
    outcome: 'completed',
  };
  const upload = (body, epoch, signed = body) => {
    const hash = createHash('sha256').update(JSON.stringify(signed)).digest('hex');
    const message = ['tomato/sessions/upload/v1', b.id, epoch, now, hash].join('\n');
    return fetch(url + '/device/sessions', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'X-Tomato-Device': b.id,
        'X-Tomato-Pairing-Epoch': String(epoch),
        'X-Tomato-Time': String(now),
        'X-Tomato-Signature': sign('sha256', Buffer.from(message),
          { key: b.privateKey, dsaEncoding: 'ieee-p1363' }).toString('hex'),
      },
      body: JSON.stringify(body),
    });
  };
  const stopped = { ...record, actualFocusSeconds: 3, outcome: 'stopped' };
  assert.equal((await upload(record, 0)).status, 204);
  assert.equal((await upload(record, 0)).status, 204);
  assert.equal((await upload(stopped, 0, record)).status, 403);
  assert.equal((await upload(stopped, 0)).status, 409);
  assert.equal((await upload({ ...record, actualFocusSeconds: 11 }, 0)).status, 400);

  const sessions = uid => db.collection(`users/${uid}/sessions`);
  const history = await sessions(owner.uid).get();
  assert.equal(history.size, 1);
  const saved = history.docs[0];
  assert.equal(saved.id, record.sessionId);
  assert.equal(saved.get('deviceId'), b.id);
  assert.equal(saved.get('endedAt').toMillis() - saved.get('startedAt').toMillis(), 10000);
  assert.equal((await post('/unlink', { deviceId: b.id }, owner.headers)).status, 200);
  const newGrant = await start(other, b);
  assert.equal((await complete(newGrant, proof(b, newGrant))).status, 200);
  assert.equal((await upload(record, 0)).status, 409);
  assert.equal((await sessions(other.uid).get()).size, 0);
  assert.equal((await sessions(owner.uid).get()).size, 1);
});

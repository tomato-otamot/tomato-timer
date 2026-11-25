const { before, after, beforeEach, test } = require('node:test');
const assert = require('node:assert/strict');
const { initializeTestEnvironment, assertFails, assertSucceeds } =
  require('@firebase/rules-unit-testing');
const { doc, collection, getDoc, getDocs, setDoc, deleteDoc, updateDoc } =
  require('firebase/firestore');
const { initializeApp, deleteApp } = require('firebase-admin/app');
const { getFirestore } = require('firebase-admin/firestore');
const { assignDevice } = require('../src/ownership.cjs');

const projectId = 'demo-tomato';
let env, app, db;
before(async () => {
  assert.equal(process.env.FIRESTORE_EMULATOR_HOST, '127.0.0.1:8080',
    'Run through npm test against the local emulator');
  env = await initializeTestEnvironment({ projectId });
  app = initializeApp({ projectId });
  db = getFirestore(app);
});
beforeEach(() => env.clearFirestore());
after(async () => {
  if (env) await env.cleanup();
  if (app) await deleteApp(app);
});

const unclaimed = { ownerUid: null, ownership: 'unclaimed' };
const claim = (uid, id) => db.runTransaction(tx => assignDevice(tx, db, uid, id));

test('only the owner can get private records; lists and client writes are denied', async () => {
  const paths = ['users/alice', 'userDeviceLinks/alice', 'devices/d1', 'pairingSessions/s1'];
  const values = [{}, { deviceId: 'd1' }, { ownerUid: 'alice', ownership: 'paired' },
    { userId: 'alice', deviceId: 'd1', status: 'pending' }];
  const alice = env.authenticatedContext('alice').firestore();
  const bob = env.authenticatedContext('bob').firestore();
  const guest = env.unauthenticatedContext().firestore();
  for (const [i, path] of paths.entries()) {
    await db.doc(path).set(values[i]);
    await assertSucceeds(getDoc(doc(alice, path)));
    for (const client of [bob, guest]) await assertFails(getDoc(doc(client, path)));
    await assertFails(getDocs(collection(alice, path.split('/')[0])));
    await assertFails(updateDoc(doc(alice, path), { extra: true }));
    await assertFails(deleteDoc(doc(alice, path)));
  }
  assert.equal((await assertSucceeds(getDoc(doc(bob, 'userDeviceLinks/bob')))).exists(), false);
  await db.doc('devices/free').set(unclaimed);
  await assertFails(getDoc(doc(bob, 'devices/free')));
  await assertFails(updateDoc(doc(bob, 'devices/free'), { ownerUid: 'bob', ownership: 'paired' }));
  for (const path of ['devices/fake', 'userDeviceLinks/bob', 'pairingSessions/fake']) {
    await assertFails(setDoc(doc(bob, path), { ownerUid: 'bob', userId: 'bob', deviceId: 'free' }));
  }
});

test('unknown device is rejected without leaving a link', async () => {
  await assert.rejects(claim('alice', 'missing'), { code: 'unknown-device' });
  assert.equal((await db.doc('userDeviceLinks/alice').get()).exists, false);
});

for (const [label, uids, ids, reason] of [
  ['two devices for one account', ['a', 'a'], ['x', 'y'], 'user-already-linked'],
  ['two accounts for one device', ['a', 'b'], ['x', 'x'], 'device-unavailable'],
]) {
  test(`concurrent claims: ${label}`, async () => {
    for (const id of new Set(ids)) await db.doc(`devices/${id}`).set(unclaimed);
    const results = await Promise.allSettled(uids.map((uid, i) => claim(uid, ids[i])));
    const winner = results.findIndex(r => r.status === 'fulfilled');
    assert.notEqual(winner, -1);
    assert.equal(results[1 - winner].reason?.code, reason);
    const links = await db.collection('userDeviceLinks').get();
    assert.equal(links.size, 1);
    assert.equal(links.docs[0].id, uids[winner]);
    assert.equal(links.docs[0].get('deviceId'), ids[winner]);
    for (const device of (await db.collection('devices').get()).docs) {
      if (device.id === ids[winner]) {
        assert.equal(device.get('ownerUid'), uids[winner]);
        assert.equal(device.get('ownership'), 'paired');
        assert.ok(device.get('linkedAt').isEqual(links.docs[0].get('linkedAt')));
      } else assert.deepEqual(device.data(), unclaimed);
    }
  });
}

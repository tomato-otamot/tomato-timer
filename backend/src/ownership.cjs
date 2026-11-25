// Server-only transaction primitive. The caller authenticates both principals
// and verifies the pairing session before invoking this inside its transaction.
const { FieldValue } = require('firebase-admin/firestore');

function reject(code) {
  throw Object.assign(new Error(code), { code });
}

function checkId(value) {
  if (typeof value !== 'string' || !value || value.includes('/') ||
      value === '.' || value === '..' || /^__.*__$/.test(value) ||
      Buffer.byteLength(value) > 1500) reject('invalid-id');
}

async function assignDevice(tx, db, uid, deviceId) {
  checkId(uid);
  checkId(deviceId);
  const link = db.collection('userDeviceLinks').doc(uid);
  const device = db.collection('devices').doc(deviceId);
  const [existing, identity] = await tx.getAll(link, device);
  if (existing.exists) reject('user-already-linked');
  if (!identity.exists) reject('unknown-device');
  if (identity.get('ownerUid') !== null ||
      identity.get('ownership') !== 'unclaimed') reject('device-unavailable');

  const linkedAt = FieldValue.serverTimestamp();
  tx.create(link, { deviceId, linkedAt });
  tx.update(device, { ownerUid: uid, ownership: 'paired', linkedAt });
}

module.exports = { assignDevice };

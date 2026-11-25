// Operator tool, not a callable function. Defaults to the local demo emulator.
const { initializeApp, deleteApp } = require('firebase-admin/app');
const { getFirestore } = require('firebase-admin/firestore');
const { enroll } = require('../src/pairing.cjs');

async function main() {
  const [id, key, mode] = process.argv.slice(2);
  if (!id || !key || (mode && mode !== '--production')) {
    throw new Error('Usage: node scripts/enroll-device.cjs DEVICE_ID PUBLIC_SEC1_HEX [--production]');
  }
  if (mode && process.env.FIRESTORE_EMULATOR_HOST) throw new Error('Unset emulator host for production.');
  if (!mode) process.env.FIRESTORE_EMULATOR_HOST = '127.0.0.1:8080';
  const app = initializeApp({ projectId: mode ? 'tomato-69b63' : 'demo-tomato' });
  try {
    await enroll(getFirestore(app), id, key);
    console.log(`Enrolled ${id} in ${app.options.projectId}.`);
  } finally { await deleteApp(app); }
}
main().catch(() => { console.error('Enrollment failed. Check arguments, permissions and existing records.'); process.exitCode = 1; });

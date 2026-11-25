const { createInterface } = require('node:readline/promises');

async function run() {
  const prompt = createInterface({ input: process.stdin, output: process.stdout });
  let uid;
  try {
    uid = (await prompt.question('Paste the Firebase Authentication UID: ')).trim();
  } finally {
    prompt.close();
  }
  if (!uid || /[<>/]/.test(uid)) throw new Error('Expected the actual test account UID.');

  // Emulator fixture: atomically create both documents, never overwrite a link.
  const root = 'projects/tomato-69b63/databases/(default)/documents';
  const write = (path, fields) => ({
    update: { name: `${root}/${path}`, fields },
    updateTransforms: [{ fieldPath: 'linkedAt', setToServerValue: 'REQUEST_TIME' }],
    currentDocument: { exists: false },
  });
  const response = await fetch(`http://127.0.0.1:8080/v1/${root}:commit`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', Authorization: 'Bearer owner' },
    body: JSON.stringify({ writes: [
      write('devices/pixel-demo', { ownerUid: { stringValue: uid }, ownership: { stringValue: 'paired' } }),
      write(`userDeviceLinks/${uid}`, { deviceId: { stringValue: 'pixel-demo' } }),
    ] }),
  });
  if (!response.ok) throw new Error(`Local Firestore: ${await response.text()}`);
  console.log('Linked pixel-demo locally. Log out and back in on the Pixel.');
}

run().catch(error => { console.error(error.message); process.exitCode = 1; });

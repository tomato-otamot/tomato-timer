import {initializeApp} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-app.js';
import {browserPopupRedirectResolver, GoogleAuthProvider, inMemoryPersistence, initializeAuth, signInWithPopup, signOut} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-auth.js';
import {doc, getFirestore, updateDoc} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-firestore.js';

const button = document.getElementById('google');
const status = document.getElementById('status');
const pairing = /^#([a-zA-Z0-9_-]{1,128})\.([0-9a-f]{32})$/.exec(location.hash);
if (pairing) history.replaceState(null, '', location.pathname);

async function preparePairing() {
  if (!pairing) {
    status.textContent = 'Tap Pair device on your ESP32 and scan the QR code it shows.';
    return;
  }
  try {
    const response = await fetch('/__/firebase/init.json', {cache: 'no-store'});
    if (!response.ok) throw new Error('Firebase setup is unavailable.');
    const config = await response.json();
    if (config.authDomain !== location.hostname) throw new Error('Open the original link from your ESP32.');
    const app = initializeApp(config);
    const auth = initializeAuth(app, {persistence: inMemoryPersistence, popupRedirectResolver: browserPopupRedirectResolver});
    const binding = doc(getFirestore(app), 'deviceBindings', pairing[1]);
    status.textContent = 'Choose the Google account where the ESP32 should save your focus sessions.';
    button.disabled = false;

    button.addEventListener('click', async () => {
      button.disabled = true;
      try {
        const provider = new GoogleAuthProvider();
        provider.setCustomParameters({prompt: 'select_account'});
        const {user} = await signInWithPopup(auth, provider);
        await updateDoc(binding, {ownerUid: user.uid, code: '', proof: pairing[2]});
        status.textContent = 'Device paired. You can close this page and use the touchscreen.';
        button.hidden = true;
        document.getElementById('stats-link').hidden = false;
        await signOut(auth).catch(() => {});
      } catch (error) {
        status.textContent = error.code === 'permission-denied' || error.code === 'not-found'
          ? 'This pairing link expired or was already used. Check the ESP32 screen.'
          : error.message;
        button.disabled = false;
      }
    });
  } catch (error) {
    status.textContent = error.message;
  }
}

preparePairing();

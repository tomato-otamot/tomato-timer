import {initializeApp} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-app.js';
import {browserPopupRedirectResolver, GoogleAuthProvider, inMemoryPersistence, initializeAuth, signInWithPopup, signOut} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-auth.js';

const button = document.getElementById('google');
const status = document.getElementById('status');
const pairing = /^#(Tomato-[0-9A-F]{12})\.([0-9A-F]{32})$/.exec(location.hash);
if (location.hash) history.replaceState(null, '', location.pathname);

const errors = {
  'session-expired': 'This QR code expired. Open Pair device on the CYD again.',
  'session-closed': 'This QR code is no longer active. Check the CYD screen.',
  'user-already-linked': 'This Google account already has a linked Sauce Mode.',
  'device-unavailable': 'This Sauce Mode is already linked to an account.',
};

async function prepare() {
  if (!pairing) {
    status.textContent = 'Tap Pair device on your CYD and scan the QR code it shows.';
    return;
  }
  const response = await fetch('/__/firebase/init.json', {cache: 'no-store'});
  if (!response.ok) throw new Error('Firebase setup is unavailable.');
  const config = await response.json();
  if (config.authDomain !== location.hostname) throw new Error('Open the original link from the CYD.');
  const auth = initializeAuth(initializeApp(config), {
    persistence: inMemoryPersistence,
    popupRedirectResolver: browserPopupRedirectResolver,
  });
  status.textContent = `Choose the Google account to link to ${pairing[1]}.`;
  button.disabled = false;

  button.addEventListener('click', async () => {
    button.disabled = true;
    try {
      const provider = new GoogleAuthProvider();
      provider.setCustomParameters({prompt: 'select_account'});
      const {user} = await signInWithPopup(auth, provider);
      status.textContent = 'Linking your Sauce Mode…';
      const result = await fetch('/api/browser-pairing', {
        method: 'POST',
        headers: {'Content-Type': 'application/json', Authorization: `Bearer ${await user.getIdToken()}`},
        body: JSON.stringify({deviceId: pairing[1], code: pairing[2]}),
      });
      const data = await result.json();
      if (!result.ok || data.status !== 'linked' || data.deviceId !== pairing[1]) {
        throw new Error(errors[data.error] ?? 'Could not confirm pairing. Try again or check the CYD screen.');
      }
      status.textContent = 'Sauce Mode paired. You can close this page and use the CYD.';
      button.hidden = true;
      document.getElementById('stats-link').hidden = false;
    } catch (error) {
      status.textContent = error.code === 'auth/popup-blocked'
        ? 'Open this page in your browser and allow the Google sign-in window.'
        : error.message;
      button.disabled = false;
    } finally {
      await signOut(auth).catch(() => {});
    }
  });
}

prepare().catch(() => {
  status.textContent = 'Could not open pairing. Check your connection and scan a fresh QR code.';
});

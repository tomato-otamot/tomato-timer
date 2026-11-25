import {initializeApp} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-app.js';
import {browserPopupRedirectResolver, browserSessionPersistence, GoogleAuthProvider, initializeAuth, onAuthStateChanged, signInWithPopup, signOut} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-auth.js';
import {collection, doc, getDocFromServer, getDocsFromServer, getFirestore, limit, orderBy, query, startAfter, where} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-firestore.js';

const byId = id => document.getElementById(id);
const shortDate = new Intl.DateTimeFormat(undefined, {month: 'short', day: 'numeric'});
const dayDate = new Intl.DateTimeFormat(undefined, {weekday: 'long', month: 'long', day: 'numeric'});
const sessionDate = new Intl.DateTimeFormat(undefined, {dateStyle: 'medium', timeStyle: 'short'});
const pageSize = 200;
const recentLimit = 10;

let auth, db, user;
let historyRequest = 0;
let deviceRequest = 0;
let historyLoading = false;
let deviceLoading = false;

function element(tag, text, className) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  if (className) node.className = className;
  return node;
}

function notice(id, message, error = false) {
  const node = byId(id);
  node.textContent = message;
  node.classList.toggle('error', error);
}

function duration(seconds) {
  const parts = [[3600, 'h'], [60, 'm'], [1, 's']];
  const labels = [];
  for (const [unit, suffix] of parts) {
    if (seconds >= unit) labels.push(Math.floor(seconds / unit) + suffix);
    seconds %= unit;
  }
  return labels.join(' ') || '0s';
}

function dayKey(date) {
  return [date.getFullYear(), date.getMonth() + 1, date.getDate()].join('-');
}

function calendarRange(numberOfDays, now = new Date()) {
  const end = new Date(now);
  end.setHours(0, 0, 0, 0);
  end.setDate(end.getDate() + 1);
  const start = new Date(end);
  start.setDate(start.getDate() - numberOfDays);
  const days = new Map();
  for (const date = new Date(start); date < end; date.setDate(date.getDate() + 1)) {
    days.set(dayKey(date), {date: new Date(date), seconds: 0});
  }
  return {start, end, days};
}

function summarize(summary, record) {
  const started = record.startedAt?.toDate?.();
  const seconds = record.actualFocusSeconds;
  if (!(started instanceof Date) || !Number.isSafeInteger(seconds) || seconds < 0 || seconds > 86400) return;
  const day = summary.days.get(dayKey(started));
  if (!day) return;

  const name = record.activityNameAtStart || 'Unknown activity';
  const deviceId = record.deviceId || '';
  const activityId = record.activityId || name;
  const key = JSON.stringify([deviceId, activityId]);
  if (!summary.activities.has(key)) summary.activities.set(key, {name, deviceId, seconds: 0});
  summary.activities.get(key).seconds += seconds;
  day.seconds += seconds;
  summary.total += seconds;
  summary.count++;
  if (summary.recent.length < recentLimit) {
    summary.recent.push({name, started, seconds, outcome: record.outcome});
  }
}

async function readHistory(uid, numberOfDays, isCurrent) {
  const calendar = calendarRange(numberOfDays);
  const summary = {...calendar, activities: new Map(), total: 0, count: 0, recent: []};
  const sessions = collection(db, 'users', uid, 'sessions');
  const scope = [
    where('startedAt', '>=', calendar.start),
    where('startedAt', '<', calendar.end),
    orderBy('startedAt', 'desc'),
    limit(pageSize)
  ];
  let cursor;
  while (isCurrent()) {
    const page = await getDocsFromServer(query(sessions, ...scope, ...(cursor ? [startAfter(cursor)] : [])));
    for (const snapshot of page.docs) summarize(summary, snapshot.data());
    if (page.docs.length < pageSize) break;
    cursor = page.docs.at(-1);
  }
  return summary;
}

function renderDaily(days) {
  const values = [...days.values()];
  const peak = Math.max(...values.map(day => day.seconds));
  const unit = peak > 3600 ? 1800 : peak > 300 ? 300 : 60;
  const maximum = Math.max(unit, Math.ceil(peak / unit) * unit);
  byId('axis-max').textContent = duration(maximum);
  byId('axis-mid').textContent = duration(maximum / 2);
  const detail = byId('daily-detail');
  const tickSpacing = values.length > 30 ? 14 : values.length > 7 ? 7 : 2;
  const bars = values.map(({date, seconds}, index) => {
    const row = element('li', undefined, 'day');
    if (seconds === 0) row.dataset.empty = '';
    const label = dayDate.format(date) + ' · ' + duration(seconds);
    const barButton = element('button');
    barButton.type = 'button';
    barButton.setAttribute('aria-label', label);
    const bar = element('span', undefined, 'bar');
    bar.style.height = (seconds / maximum * 100) + '%';
    barButton.append(bar);
    for (const event of ['focus', 'click', 'pointerenter']) {
      barButton.addEventListener(event, () => {detail.textContent = label;});
    }
    const tick = index === values.length - 1 || (index < values.length - 2 && index % tickSpacing === 0);
    const tickLabel = element('span', tick ? shortDate.format(date) : '', 'day-label');
    tickLabel.setAttribute('aria-hidden', 'true');
    row.append(barButton, tickLabel);
    return row;
  });
  byId('daily-bars').replaceChildren(...bars);
  const latest = values.at(-1);
  detail.textContent = dayDate.format(latest.date) + ' · ' + duration(latest.seconds);
}

function renderActivities(activities) {
  const rows = [...activities.values()].sort((a, b) => b.seconds - a.seconds || a.name.localeCompare(b.name));
  const maximum = Math.max(rows[0].seconds, 1);
  const names = new Map();
  for (const {name} of rows) names.set(name, (names.get(name) || 0) + 1);
  byId('activity-bars').replaceChildren(...rows.map(({name, deviceId, seconds}) => {
    const row = element('li', undefined, 'activity-row');
    const label = names.get(name) > 1 && deviceId ? name + ' · ' + deviceId.slice(-6) : name;
    const track = element('div', undefined, 'track');
    track.setAttribute('aria-hidden', 'true');
    const fill = element('span');
    fill.style.width = (seconds / maximum * 100) + '%';
    track.append(fill);
    row.append(element('span', label, 'activity-name'), element('span', duration(seconds), 'activity-time'), track);
    return row;
  }));
}

function renderHistory(summary) {
  byId('focus-total').textContent = duration(summary.total);
  byId('session-total').textContent = summary.count.toLocaleString();
  byId('day-total').textContent = [...summary.days.values()].filter(day => day.seconds > 0).length.toLocaleString();
  renderDaily(summary.days);
  renderActivities(summary.activities);
  byId('recent-sessions').replaceChildren(...summary.recent.map(({name, started, seconds, outcome}) => {
    const row = element('tr');
    const result = outcome === 'completed' ? 'Completed' : 'Stopped early';
    for (const text of [name, sessionDate.format(started), duration(seconds), result]) row.append(element('td', text));
    return row;
  }));
  byId('history').hidden = false;
  const scroll = byId('daily-scroll');
  scroll.scrollLeft = scroll.scrollWidth;
}

function updateRefresh() {
  byId('refresh').disabled = historyLoading || deviceLoading;
}

async function loadHistory() {
  if (!user) return;
  const requested = ++historyRequest;
  const uid = user.uid;
  const isCurrent = () => user?.uid === uid && requested === historyRequest;
  historyLoading = true;
  updateRefresh();
  byId('history').hidden = true;
  notice('history-status', 'Loading sessions…');
  try {
    const summary = await readHistory(uid, Number(byId('range').value), isCurrent);
    if (!isCurrent()) return;
    if (summary.count) {
      renderHistory(summary);
      notice('history-status', '');
    } else {
      notice('history-status', 'No uploaded sessions in this date range.');
    }
  } catch (error) {
    if (isCurrent()) notice('history-status', readError(error, 'sessions'), true);
  } finally {
    if (isCurrent()) {
      historyLoading = false;
      updateRefresh();
    }
  }
}

function renderDevice(deviceId, activities) {
  const card = element('article', undefined, 'device');
  card.append(element('h3', deviceId));
  if (!activities?.length) {
    card.append(element('p', activities ? 'No activities configured.' : 'Waiting for the first sync.', 'caption'));
    return card;
  }
  const list = element('ul');
  for (const activity of activities) {
    const row = element('li');
    row.append(element('span', activity.name), element('span', duration(activity.seconds)));
    list.append(row);
  }
  card.append(list);
  return card;
}

async function loadDevices() {
  if (!user) return;
  const requested = ++deviceRequest;
  const uid = user.uid;
  const isCurrent = () => user?.uid === uid && requested === deviceRequest;
  deviceLoading = true;
  updateRefresh();
  byId('devices').replaceChildren();
  notice('device-status', 'Loading activities…');
  try {
    const saved = await getDocFromServer(doc(db, 'users', uid, 'activitiesConfig', 'current')).catch(error => {
      if (error.code === 'permission-denied') return null;
      throw error;
    });
    if (!isCurrent()) return;
    if (saved?.exists()) {
      const {deviceId, activities} = saved.data();
      byId('devices').replaceChildren(renderDevice(deviceId || 'Activities', activities));
      notice('device-status', '');
      return;
    }
    const [linked, bindings] = await Promise.allSettled([
      getDocFromServer(doc(db, 'userDeviceLinks', uid)),
      getDocsFromServer(query(collection(db, 'deviceBindings'), where('ownerUid', '==', uid))),
    ]);
    if (!isCurrent()) return;
    const linkedId = linked.status === 'fulfilled' ? linked.value.data()?.deviceId : undefined;
    const devices = typeof linkedId === 'string' && /^Tomato-[0-9A-F]{12}$/.test(linkedId)
      ? [{id: linkedId, label: linkedId}] : [];
    if (bindings.status === 'fulfilled') {
      devices.push(...bindings.value.docs.map(binding => ({
        id: binding.id, label: binding.data().deviceId || 'Paired CYD',
      })));
    }
    const results = await Promise.allSettled(devices.map(async ({id, label}) => {
      const settings = await getDocFromServer(doc(db, 'users', uid, 'devices', id, 'settings', 'activities'));
      return renderDevice(label, settings.data()?.activities);
    }));
    if (!isCurrent()) return;
    const cards = results.filter(result => result.status === 'fulfilled').map(result => result.value);
    byId('devices').replaceChildren(...cards);
    if (cards.length < results.length || linked.status === 'rejected' || bindings.status === 'rejected') {
      notice('device-status', 'Some activity lists could not be loaded. Refresh to retry.', true);
    } else {
      notice('device-status', results.length ? '' : 'Pair a CYD with this Google account to see its activities.');
    }
  } catch (error) {
    if (isCurrent()) notice('device-status', readError(error, 'activities'), true);
  } finally {
    if (isCurrent()) {
      deviceLoading = false;
      updateRefresh();
    }
  }
}

function readError(error, subject) {
  return error.code === 'permission-denied'
    ? 'Could not read ' + subject + '. Check that you signed in with the paired Google account and that the project’s Firestore rules are published.'
    : 'Could not load ' + subject + '. Check your connection and try Refresh.';
}

function refresh() {
  void loadHistory();
  void loadDevices();
}

function showAccount(account) {
  ++historyRequest;
  ++deviceRequest;
  historyLoading = deviceLoading = false;
  user = account;
  byId('account').hidden = !user;
  byId('account-name').textContent = user?.email || user?.displayName || '';
  byId('dashboard').hidden = !user;
  byId('sign-in-panel').hidden = Boolean(user);
  notice('auth-status', '');
  byId('history').hidden = true;
  for (const id of ['focus-total', 'session-total', 'day-total', 'daily-bars', 'daily-detail',
    'activity-bars', 'recent-sessions', 'devices']) byId(id).replaceChildren();
  if (user) refresh();
}

async function initialize() {
  const response = await fetch('/__/firebase/init.json', {cache: 'no-store'});
  if (!response.ok) throw new Error('Firebase setup is unavailable. Open Stats on your project’s Firebase Hosting site.');
  const app = initializeApp(await response.json());
  auth = initializeAuth(app, {persistence: browserSessionPersistence, popupRedirectResolver: browserPopupRedirectResolver});
  db = getFirestore(app);

  const signIn = byId('sign-in');
  onAuthStateChanged(auth, showAccount);
  signIn.disabled = false;
  signIn.addEventListener('click', async () => {
    signIn.disabled = true;
    notice('auth-status', '');
    try {
      const provider = new GoogleAuthProvider();
      provider.setCustomParameters({prompt: 'select_account'});
      await signInWithPopup(auth, provider);
    } catch (error) {
      const message = error.code === 'auth/popup-blocked' ? 'Allow the Google sign-in popup and try again.' : error.message;
      notice('auth-status', message, true);
    } finally {
      signIn.disabled = false;
    }
  });
  byId('sign-out').addEventListener('click', async event => {
    const button = event.currentTarget;
    button.disabled = true;
    try {
      await signOut(auth);
    } catch {
      notice('auth-status', 'Could not sign out. Try again.', true);
    } finally {
      button.disabled = false;
    }
  });
  byId('range').addEventListener('change', loadHistory);
  byId('refresh').addEventListener('click', refresh);
}

initialize().catch(error => notice('auth-status', error.message || 'Could not load Firebase sign-in.', true));

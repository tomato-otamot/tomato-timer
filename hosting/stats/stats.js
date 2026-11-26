import {initializeApp} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-app.js';
import {browserPopupRedirectResolver, browserSessionPersistence, GoogleAuthProvider, initializeAuth, onAuthStateChanged, signInWithPopup, signOut} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-auth.js';
import {collection, doc, getDocFromServer, getDocsFromServer, getFirestore, limit, orderBy, query, startAfter, where} from 'https://www.gstatic.com/firebasejs/13.4.0/firebase-firestore.js';

const byId = id => document.getElementById(id);
const shortDate = new Intl.DateTimeFormat(undefined, {month: 'short', day: 'numeric'});
const dayDate = new Intl.DateTimeFormat(undefined, {weekday: 'long', month: 'long', day: 'numeric'});
const sessionDate = new Intl.DateTimeFormat(undefined, {dateStyle: 'medium', timeStyle: 'short'});
const pageSize = 200;
const recentLimit = 10;
const chartPalette = ['#ff7163', '#5ad7c5', '#f4c66a', '#96b9ff', '#d5a0f1',
  '#aadc79', '#ff9fc0', '#79d3f8', '#f99b70', '#b4aaff'];
const recipeColors = new Map();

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
    days.set(dayKey(date), {date: new Date(date), seconds: 0, recipes: new Map(), sessions: []});
  }
  return {start, end, days};
}

function summarize(summary, record) {
  const started = record.startedAt?.toDate?.();
  const seconds = record.actualFocusSeconds;
  if (!(started instanceof Date) || !Number.isSafeInteger(seconds) || seconds < 0 || seconds > 86400) return;
  const day = summary.days.get(dayKey(started));
  if (!day) return;

  const name = record.activityNameAtStart || 'Unknown recipe';
  const deviceId = record.deviceId || '';
  const activityId = record.activityId || name;
  const key = JSON.stringify([deviceId, activityId]);
  if (!summary.activities.has(key)) summary.activities.set(key, {name, deviceId, activityId, seconds: 0});
  summary.activities.get(key).seconds += seconds;
  if (seconds > 0) day.recipes.set(key, (day.recipes.get(key) ?? 0) + seconds);
  day.seconds += seconds;
  summary.total += seconds;
  summary.count++;
  if (record.outcome === 'completed') summary.completed++;
  const session = {name, started, seconds, outcome: record.outcome};
  day.sessions.push(session);
  if (summary.recent.length < recentLimit) {
    summary.recent.push(session);
  }
}

async function readHistory(uid, numberOfDays, isCurrent) {
  const calendar = calendarRange(numberOfDays);
  const summary = {...calendar, activities: new Map(), total: 0, count: 0, completed: 0, recent: []};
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

function describeRecipes(activities) {
  const rows = [...activities].sort(([a], [b]) => a.localeCompare(b));
  const names = new Map();
  for (const [, {name}] of rows) names.set(name, (names.get(name) ?? 0) + 1);
  return new Map(rows.map(([key, recipe]) => {
    if (!recipeColors.has(key)) {
      const index = recipeColors.size;
      recipeColors.set(key, chartPalette[index] ?? `hsl(${index * 137.508 % 360} 72% 70%)`);
    }
    const {name, deviceId, activityId} = recipe;
    const suffix = [deviceId.slice(-6), activityId.slice(-4)].filter(Boolean).join('/');
    const label = names.get(name) > 1 ? name + ' · ' + suffix : name;
    return [key, {...recipe, label, color: recipeColors.get(key)}];
  }));
}

function renderDaily(days, recipes, onSelect) {
  const values = [...days.values()];
  const peak = Math.max(...values.map(day => day.seconds));
  const unit = peak > 3600 ? 1800 : peak > 300 ? 300 : 60;
  const maximum = Math.max(unit, Math.ceil(peak / unit) * unit);
  byId('axis-max').textContent = duration(maximum);
  byId('axis-mid').textContent = duration(maximum / 2);
  const detail = byId('daily-detail');
  const clear = byId('clear-day');
  let selectedButton;
  function select(day, button, label) {
    selectedButton?.setAttribute('aria-pressed', 'false');
    selectedButton = button;
    selectedButton?.setAttribute('aria-pressed', 'true');
    clear.hidden = !day;
    detail.textContent = label ?? 'Select a day to see its tomatoes.';
    onSelect(day);
  }
  clear.onclick = () => {
    select();
    byId('recent-heading').focus();
  };
  const tickSpacing = values.length > 30 ? 14 : values.length > 7 ? 7 : 2;
  const bars = values.map((day, index) => {
    const {date, seconds} = day;
    const row = element('li', undefined, 'day');
    if (seconds === 0) row.dataset.empty = '';
    const bar = element('span', undefined, 'bar');
    bar.style.height = (seconds / maximum * 100) + '%';
    bar.setAttribute('aria-hidden', 'true');
    const breakdown = [];
    for (const [key, amount] of [...day.recipes].sort(([a], [b]) => a.localeCompare(b))) {
      const {color, label} = recipes.get(key);
      const segment = element('span', undefined, 'bar-segment');
      segment.style.height = (amount / seconds * 100) + '%';
      segment.style.backgroundColor = color;
      bar.append(segment);
      breakdown.push(label + ' ' + duration(amount));
    }
    const label = [dayDate.format(date), duration(seconds), ...breakdown].join(' · ');
    const barButton = element('button');
    barButton.type = 'button';
    barButton.setAttribute('aria-label', label);
    barButton.setAttribute('aria-pressed', 'false');
    barButton.setAttribute('aria-controls', 'recent-sessions');
    barButton.title = label;
    barButton.append(bar);
    barButton.addEventListener('click', () => select(day, barButton, label));
    const tick = index === values.length - 1 || (index < values.length - 2 && index % tickSpacing === 0);
    const tickLabel = element('span', tick ? shortDate.format(date) : '', 'day-label');
    tickLabel.setAttribute('aria-hidden', 'true');
    row.append(barButton, tickLabel);
    return row;
  });
  byId('daily-bars').replaceChildren(...bars);
  const legend = [...recipes.values()].filter(recipe => recipe.seconds > 0).map(({label, color}) => {
    const row = element('li');
    const swatch = element('span', undefined, 'legend-swatch');
    swatch.style.backgroundColor = color;
    swatch.setAttribute('aria-hidden', 'true');
    row.append(swatch, element('span', label));
    return row;
  });
  byId('daily-legend').replaceChildren(...legend);
  select();
}

function renderActivities(recipes) {
  const rows = [...recipes.values()].sort((a, b) => b.seconds - a.seconds || a.label.localeCompare(b.label));
  const maximum = Math.max(rows[0].seconds, 1);
  byId('activity-bars').replaceChildren(...rows.map(({label, color, seconds}) => {
    const row = element('li', undefined, 'activity-row');
    const track = element('div', undefined, 'track');
    track.setAttribute('aria-hidden', 'true');
    const fill = element('span');
    fill.style.width = (seconds / maximum * 100) + '%';
    fill.style.backgroundColor = color;
    track.append(fill);
    row.append(element('span', label, 'activity-name'), element('span', duration(seconds), 'activity-time'), track);
    return row;
  }));
}

function renderSessions(sessions, date) {
  byId('recent-heading').textContent = date ? 'Tomatoes · ' + dayDate.format(date) : 'Recent tomatoes';
  byId('session-status').hidden = sessions.length > 0;
  const list = document.createDocumentFragment();
  for (const {name, started, seconds, outcome} of sessions) {
    const row = element('li', undefined, 'session');
    const start = element('time', sessionDate.format(started), 'session-start');
    start.dateTime = started.toISOString();
    const result = outcome === 'completed' ? 'Tomato picked' : 'Stopped early';
    row.append(element('strong', name, 'session-name'), element('span', duration(seconds), 'session-time'),
      start, element('span', result, 'session-outcome'));
    list.append(row);
  }
  byId('recent-sessions').replaceChildren(list);
}

function renderHistory(summary) {
  byId('focus-total').textContent = duration(summary.total);
  byId('tomato-total').textContent = summary.completed.toLocaleString();
  byId('day-total').textContent = [...summary.days.values()].filter(day => day.seconds > 0).length.toLocaleString();
  const recipes = describeRecipes(summary.activities);
  renderDaily(summary.days, recipes, day => renderSessions(day?.sessions ?? summary.recent, day?.date));
  renderActivities(recipes);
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
  byId('clear-day').onclick = null;
  notice('history-status', 'Loading tomatoes…');
  try {
    const summary = await readHistory(uid, Number(byId('range').value), isCurrent);
    if (!isCurrent()) return;
    if (summary.count) {
      renderHistory(summary);
      notice('history-status', '');
    } else {
      notice('history-status', 'No synced tomatoes in this date range.');
    }
  } catch (error) {
    if (isCurrent()) notice('history-status', readError(error, 'tomatoes'), true);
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
    card.append(element('p', activities ? 'No recipes configured.' : 'Waiting for the first sync.', 'caption'));
    return card;
  }
  const list = element('ul');
  for (const activity of activities) {
    const row = element('li');
    const timing = `${duration(activity.tomato_time)} per tomato · ${duration(activity.short_break)} short break · ${activity.all_gold} tomatoes per All Gold · ${duration(activity.long_break)} long break`;
    row.append(element('span', activity.name), element('span', timing));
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
  notice('device-status', 'Loading recipes…');
  try {
    const saved = await getDocFromServer(doc(db, 'users', uid, 'activitiesConfig', 'current'));
    if (!isCurrent()) return;
    if (saved?.exists()) {
      const {deviceId, activities} = saved.data();
      byId('devices').replaceChildren(renderDevice(deviceId || 'Recipes', activities));
      notice('device-status', '');
    } else {
      notice('device-status', 'Waiting for the first recipe sync from your CYD.');
    }
  } catch (error) {
    if (isCurrent()) notice('device-status', readError(error, 'recipes'), true);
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
  if (user?.uid !== account?.uid) recipeColors.clear();
  user = account;
  byId('account').hidden = !user;
  byId('account-name').textContent = user?.email || user?.displayName || '';
  byId('dashboard').hidden = !user;
  byId('sign-in-panel').hidden = Boolean(user);
  notice('auth-status', '');
  byId('history').hidden = true;
  byId('clear-day').onclick = null;
  for (const id of ['focus-total', 'tomato-total', 'day-total', 'daily-bars', 'daily-detail', 'daily-legend',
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

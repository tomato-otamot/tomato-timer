#pragma once

const char ACTIVITY_PAGE_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Focus activities</title>
<style>
*{box-sizing:border-box}
body{margin:0;background:#eef2eb;color:#172e22;font:16px/1.5 system-ui,sans-serif}
main{max-width:740px;margin:auto;padding:32px 16px}
h1{font-size:2rem;line-height:1.15;margin:0 0 8px}
p{margin:0 0 20px}
fieldset{border:0;margin:0;padding:0;min-width:0}
.row{display:grid;grid-template-columns:minmax(0,1fr) 110px auto;align-items:end;gap:10px;margin-bottom:10px;padding:12px;background:white;border:1px solid #cad6cc;border-radius:10px}
label{display:block;font-size:.85rem;font-weight:650}
input,button{font:inherit;border-radius:7px;border:1px solid #84998b;padding:8px 10px;min-height:44px}
input{display:block;width:100%;margin-top:4px}
button{cursor:pointer;background:white;color:#234834}
button:disabled{opacity:.55;cursor:default}
.primary{background:#234834;color:white;border-color:#234834}
.actions{display:flex;flex-wrap:wrap;gap:8px}
#status{margin-top:14px;min-height:1.5em}
#status.error{color:#9b281e}
@media(max-width:590px){.row{grid-template-columns:minmax(0,1fr) 95px}.row .actions{grid-column:1/-1}}
</style>
</head>
<body>
<main>
  <h1>Focus activities</h1>
  <p>Set the activities and durations shown on this CYD.</p>
  <form id="editor" hidden>
    <fieldset id="controls">
      <div id="activities"></div>
      <div class="actions">
        <button type="button" id="add">Add activity</button>
        <button type="submit" class="primary">Save to device</button>
        <button type="button" id="reload">Reload from device</button>
      </div>
    </fieldset>
  </form>
  <p id="status" role="status">Loading activities…</p>
</main>
<script>
const editor = document.getElementById('editor');
const controls = document.getElementById('controls');
const list = document.getElementById('activities');
const add = document.getElementById('add');
const statusLine = document.getElementById('status');
let rows = [];
let revision;
let maxActivities;
let minSeconds;
let maxSeconds;
let maxNameBytes;
let checkTimer;

function status(message, error = false) {
  statusLine.textContent = message;
  statusLine.className = error ? 'error' : '';
}

async function request(options) {
  const response = await fetch('/api/activities', {cache: 'no-store', ...options});
  const result = await response.json();
  if (!response.ok) throw new Error(result.error || 'The device could not complete the request.');
  return result;
}

function duration(seconds) {
  return Math.floor(seconds / 60) + ':' + String(seconds % 60).padStart(2, '0');
}

function button(text, label, click, disabled = false) {
  const control = document.createElement('button');
  control.type = 'button';
  control.textContent = text;
  control.setAttribute('aria-label', label);
  control.disabled = disabled;
  control.addEventListener('click', click);
  return control;
}

function field(title, value, edit) {
  const label = document.createElement('label');
  label.textContent = title;
  const input = document.createElement('input');
  input.value = value;
  input.addEventListener('input', () => edit(input.value));
  label.append(input);
  return label;
}

function move(index, direction) {
  const [row] = rows.splice(index, 1);
  rows.splice(index + direction, 0, row);
  render();
}

function render() {
  list.replaceChildren();
  for (const [index, row] of rows.entries()) {
    const element = document.createElement('div');
    element.className = 'row';
    const actions = document.createElement('div');
    actions.className = 'actions';
    actions.append(
      button('↑', 'Move activity up', () => move(index, -1), index === 0),
      button('↓', 'Move activity down', () => move(index, 1), index === rows.length - 1),
      button('Remove', 'Remove activity', () => {rows.splice(index, 1); render();})
    );
    element.append(
      field('Activity name', row.name, value => {row.name = value;}),
      field('Time (mm:ss)', row.time, value => {row.time = value;}),
      actions
    );
    list.append(element);
  }
  add.disabled = rows.length >= maxActivities;
}

function apply(result) {
  revision = result.revision;
  maxActivities = result.maxActivities;
  maxNameBytes = result.maxNameBytes;
  minSeconds = result.minSeconds;
  maxSeconds = result.maxSeconds;
  rows = result.activities.map(activity => ({...activity, time: duration(activity.seconds)}));
  editor.hidden = false;
  render();
}

function watchSync(expectedRevision) {
  clearTimeout(checkTimer);
  checkTimer = setTimeout(async () => {
    try {
      const result = await request();
      if (revision !== expectedRevision) return;
      if (result.revision !== expectedRevision) {
        status('The device has a newer list. Reload from the device before saving.');
      } else if (result.synced) {
        status('Saved to device and copied to Firestore.');
      } else {
        watchSync(expectedRevision);
      }
    } catch {
      if (revision === expectedRevision) watchSync(expectedRevision);
    }
  }, 4000);
}

async function load() {
  clearTimeout(checkTimer);
  controls.disabled = true;
  try {
    const result = await request();
    apply(result);
    status(result.synced ? 'Activity list is up to date.' : 'Activity list loaded from the device. Firestore sync is pending.');
    if (!result.synced) watchSync(revision);
  } catch (error) {
    status(error.message, true);
  } finally {
    controls.disabled = false;
  }
}

add.addEventListener('click', () => {
  rows.push({id: '', name: '', time: '25:00'});
  render();
  list.lastElementChild.querySelector('input').focus();
});
document.getElementById('reload').addEventListener('click', load);
editor.addEventListener('submit', async event => {
  event.preventDefault();
  clearTimeout(checkTimer);
  controls.disabled = true;
  try {
    const activities = rows.map((row, index) => {
      const name = row.name.trim();
      if (!name || new TextEncoder().encode(name).length > maxNameBytes) {
        throw new Error('Check the name for activity ' + (index + 1) + '. Use 1–' + maxNameBytes + ' bytes.');
      }
      const parts = /^(\d{1,3}):([0-5]\d)$/.exec(row.time.trim());
      const seconds = parts ? Number(parts[1]) * 60 + Number(parts[2]) : 0;
      if (seconds < minSeconds || seconds > maxSeconds) {
        throw new Error('Enter a duration in mm:ss between ' + duration(minSeconds) + ' and ' + duration(maxSeconds) + '.');
      }
      return {id: row.id, name, seconds};
    });
    const result = await request({
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({revision, activities})
    });
    apply(result);
    status(result.synced ? 'Saved to device and copied to Firestore.' : 'Saved to device. Firestore sync is pending.');
    if (!result.synced) watchSync(revision);
  } catch (error) {
    status(error.message, true);
  } finally {
    controls.disabled = false;
  }
});
load();
</script>
</body>
</html>
)HTML";

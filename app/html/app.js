'use strict';

const byId = id => document.getElementById(id);
const form = byId('config');
const fields = byId('fields');
const inputs = [...form.querySelectorAll('input')];
const overlay = byId('overlay');
const viewport = byId('viewport');
const video = byId('video');
const species = ['cat', 'dog'];
const endpoint = 'api.cgi';
const stream = '/axis-cgi/mjpg/video.cgi?resolution=1280x720&camera=1';
const staleMs = 3000;

let current = null;
let dirty = false;
let saving = false;
let connected = false;
let polling = null;
let pollTimer;
let streamTimer;
let failures = 0;
let lastData = null;
let receivedAt = 0;
let historyKey;
let previousBoxes;

function write(node, value) {
  if (node.textContent !== value) node.textContent = value;
}

function readSettings() {
  return Object.fromEntries(inputs.map(input => [
    input.name, input.type === 'checkbox' ? input.checked : input.valueAsNumber
  ]));
}

function updateButtons() {
  fields.disabled = !connected || saving || !current;
  byId('save').disabled = !dirty || fields.disabled;
  byId('undo').hidden = !dirty || saving;
  write(byId('save').querySelector('span'), saving ? 'Saving…' : 'Save settings');
}

function refreshControls() {
  const values = readSettings();
  dirty = inputs.some(input => values[input.name] !== current[input.name]);
  for (const input of inputs) {
    if (input.type !== 'range') continue;
    const value = input.valueAsNumber;
    const unit = {
      confidence: '%', fps: ' fps', hold: ' s', confirm: value === 1 ? ' frame' : ' frames'
    }[input.name];
    const pct = 100 * (value - Number(input.min)) / (Number(input.max) - Number(input.min));
    input.style.setProperty('--fill', pct + '%');
    input.setAttribute('aria-valuetext', value + unit);
    write(form.querySelector('output[for="' + input.name + '"]'), value + unit);
  }
  updateButtons();
}

function restoreSettings() {
  for (const input of inputs) {
    if (input.type === 'checkbox') input.checked = current[input.name];
    else input.value = current[input.name];
  }
  refreshControls();
}

function feedback(message, error = false) {
  byId('feedback').classList.toggle('warn', error);
  write(byId('feedback'), message);
}

form.addEventListener('input', () => {
  feedback('');
  refreshControls();
});

byId('undo').addEventListener('click', () => {
  restoreSettings();
  feedback('');
});

function drawBoxes(items) {
  const key = JSON.stringify(items);
  if (key === previousBoxes) return;
  previousBoxes = key;
  const fragment = document.createDocumentFragment();
  for (const {label, x, y, w, h, score} of items) {
    if (!species.includes(label) || ![x,y,w,h,score].every(Number.isFinite)) continue;
    const box = document.createElement('div');
    box.className = 'box ' + label;
    Object.assign(box.style, {
      left: x * 100 + '%', top: y * 100 + '%', width: w * 100 + '%', height: h * 100 + '%'
    });
    const tag = document.createElement('span');
    tag.textContent = (label === 'cat' ? 'Cat ' : 'Dog ') + Math.round(score * 100) + '%';
    tag.classList.toggle('inside', y < 0.16);
    tag.classList.toggle('right', x > 0.65);
    box.append(tag);
    fragment.append(box);
  }
  overlay.replaceChildren(fragment);
}

function drawHistory(entries) {
  const key = JSON.stringify(entries);
  if (key === historyKey) return;
  historyKey = key;
  const fragment = document.createDocumentFragment();
  const now = new Date();
  const times = new Intl.DateTimeFormat(undefined, {timeStyle: 'medium'});
  const dates = new Intl.DateTimeFormat(undefined, {month: 'short', day: 'numeric'});
  const sorted = [...entries].sort((a,b) => b.time - a.time);
  for (const {label, count, score, time} of sorted) {
    if (!species.includes(label) || !Number.isFinite(time)) continue;
    const item = document.createElement('li');
    item.className = label;
    const icon = document.querySelector('.counts .' + label + ' svg').cloneNode(true);
    const text = document.createElement('span');
    const pet = label === 'cat' ? 'Cat' : 'Dog';
    text.textContent = count > 1 ? count + ' ' + pet.toLowerCase() + 's detected' : pet + ' detected';
    const confidence = document.createElement('span');
    confidence.className = 'score';
    confidence.textContent = Math.round(score * 100) + '%';
    confidence.title = 'Confidence';
    const stamp = new Date(time * 1000);
    const when = document.createElement('time');
    when.dateTime = stamp.toISOString();
    when.title = stamp.toLocaleString();
    const day = now.toDateString() === stamp.toDateString() ? '' : dates.format(stamp) + ' ';
    when.textContent = day + times.format(stamp);
    item.append(icon, text, confidence, when);
    fragment.append(item);
  }
  byId('empty').hidden = fragment.childElementCount > 0;
  write(byId('empty'), 'No confirmed events this session.');
  byId('entries').replaceChildren(fragment);
}

function reportHealth() {
  const elapsed = performance.now() - receivedAt;
  const data = lastData;
  const age = data && data.age_ms >= 0 ? Math.round(data.age_ms + elapsed) : -1;
  const offline = !connected || !data || elapsed > staleMs;
  const paused = !!data && !data.settings.cats && !data.settings.dogs;
  const fresh = !offline && data.ready && age >= 0 && age < staleMs;
  const eventsReady = !offline && data.events_ready;
  byId('rules-state').classList.toggle('ok', !!eventsReady);
  write(byId('rules-state'), offline ? 'Unavailable' : eventsReady ? 'Connected' : 'Pending');
  const state = byId('state');
  let message = '';
  if (offline) {
    write(state, 'Disconnected');
    message = 'Cannot reach the detector. Retrying automatically…';
    if (!data) write(byId('empty'), 'Activity unavailable.');
  } else if (paused) {
    write(state, 'Paused');
    message = 'Turn on cats or dogs in detection settings to resume.';
  } else if (!data.ready || age < 0) {
    write(state, 'Waiting');
    message = data.status || 'Waiting for the first frame.';
  } else if (!fresh) {
    write(state, 'Delayed');
    message = 'Analysis frames are delayed. Detection boxes are hidden until analysis resumes.';
  } else {
    write(state, 'Analyzing');
  }
  state.className = fresh && !paused ? 'ok' : 'warn';
  state.title = offline ? '' : data.status;
  byId('warning').hidden = !message;
  write(byId('warning'), message);
  write(byId('speed'), fresh && !paused ? data.fps.toFixed(1) + ' fps' : '— fps');
  const ageText = age < 1000 ? age + ' ms' : Math.floor(age / 1000) + ' s';
  write(byId('age'), age >= 0 ? 'Last analysis · ' + ageText + ' ago' : 'No frame yet');
  for (const pet of species) {
    const enabled = data && data.settings[pet + 's'];
    const count = fresh && enabled ? data[pet + 's'] : null;
    const active = !!(fresh && enabled && data.active[pet]);
    const badge = byId(pet + '-state');
    write(byId(pet + '-count'), count === null ? '—' : String(count));
    badge.classList.toggle('active', active);
    let label = 'Waiting';
    if (data && !enabled) label = 'Off';
    else if (active) label = count ? 'Active' : 'Holding';
    else if (fresh) label = count ? 'Pending' : 'Clear';
    write(badge, label);
  }
  drawBoxes(fresh && !paused && !overlay.hidden ? data.detections : []);
}

function accept(data) {
  const changed = !current || inputs.some(input => data.settings[input.name] !== current[input.name]);
  lastData = data;
  receivedAt = performance.now();
  connected = true;
  failures = 0;
  current = data.settings;
  if (changed && !dirty) restoreSettings();
  else if (changed) refreshControls();
  updateButtons();
  write(byId('backend'), data.backend || '—');
  drawHistory(data.history);
  reportHealth();
}

async function request(controller, settings) {
  const timer = setTimeout(() => controller.abort(), settings ? 7500 : 3800);
  try {
    const options = {cache: 'no-store', signal: controller.signal, mode: 'same-origin'};
    if (settings) {
      options.method = 'POST';
      options.headers = {'Content-Type': 'application/json', 'X-Pet-Request': '1'};
      options.body = JSON.stringify(settings);
    }
    const response = await fetch(endpoint, options);
    if (!response.ok) throw new Error('HTTP ' + response.status);
    const data = await response.json();
    if (!data.settings || !data.active || !Number.isFinite(data.fps) ||
        !Array.isArray(data.detections) || !Array.isArray(data.history)) {
      throw new Error('Invalid detector response');
    }
    return data;
  } finally {
    clearTimeout(timer);
  }
}

function schedule() {
  clearTimeout(pollTimer);
  if (!document.hidden && !saving) {
    const delay = failures ? Math.min(8000, 500 * 2 ** failures) : 350;
    pollTimer = setTimeout(poll, delay);
  }
}

function cancelPoll() {
  clearTimeout(pollTimer);
  if (polling) polling.abort();
  polling = null;
}

async function poll() {
  if (polling || document.hidden || saving) return;
  const controller = new AbortController();
  polling = controller;
  try {
    const data = await request(controller);
    if (polling === controller) accept(data);
  } catch {
    if (polling !== controller) return;
    connected = false;
    failures++;
    updateButtons();
    reportHealth();
  } finally {
    if (polling === controller) {
      polling = null;
      schedule();
    }
  }
}

form.addEventListener('submit', async event => {
  event.preventDefault();
  if (!dirty || !connected || saving) return;
  const settings = readSettings();
  cancelPoll();
  saving = true;
  updateButtons();
  feedback('');
  try {
    const data = await request(new AbortController(), settings);
    dirty = false;
    accept(data);
    restoreSettings();
    feedback('Settings saved on the camera.');
  } catch {
    feedback('Could not confirm the changes. Check the connection and try again.', true);
  } finally {
    saving = false;
    updateButtons();
    schedule();
  }
});

function streamReady() {
  if (document.hidden || !video.naturalWidth) return;
  clearTimeout(streamTimer);
  video.hidden = false;
  byId('stream-state').hidden = true;
}

function streamFailed() {
  if (document.hidden) return;
  clearTimeout(streamTimer);
  video.hidden = true;
  byId('stream-state').hidden = false;
  write(byId('stream-message'), 'Live video unavailable.');
  byId('retry').hidden = false;
}

function openVideo() {
  clearTimeout(streamTimer);
  video.hidden = true;
  byId('stream-state').hidden = false;
  byId('retry').hidden = true;
  write(byId('stream-message'), 'Opening live view…');
  video.src = stream;
  streamTimer = setTimeout(() => video.naturalWidth ? streamReady() : streamFailed(), 10000);
}

video.addEventListener('load', streamReady);
video.addEventListener('error', streamFailed);
byId('retry').addEventListener('click', openVideo);
byId('toggle').addEventListener('click', event => {
  overlay.hidden = !overlay.hidden;
  event.currentTarget.setAttribute('aria-pressed', String(!overlay.hidden));
  if (lastData) reportHealth();
});

byId('expand').hidden = !document.fullscreenEnabled;
byId('expand').addEventListener('click', async () => {
  try { await viewport.requestFullscreen(); }
  catch { byId('expand').hidden = true; }
});
byId('exit').addEventListener('click', () => document.exitFullscreen());

document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    cancelPoll();
    clearTimeout(streamTimer);
    video.removeAttribute('src');
    drawBoxes([]);
  } else {
    openVideo();
    poll();
  }
});

// Never leave old boxes over a live feed when an API request stalls.
setInterval(() => {
  if (lastData && !document.hidden && performance.now() - receivedAt > 950) reportHealth();
}, 500);

if (!document.hidden) {
  openVideo();
  poll();
}

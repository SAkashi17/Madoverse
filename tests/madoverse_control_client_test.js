// Madoverse control page under a mocked DOM and fetch (SPEC 14.1, F26, T31 client part, T51
// token part): status and library rendering, scene activation, playback, volume, mute, loop,
// tracking on/off, the session token on every command, Studio absent, error messages.
'use strict';
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');

const source = fs.readFileSync(path.join(__dirname, '..', 'web', 'madoverse', 'control.js'), 'utf8');
const tick = () => new Promise((resolve) => setImmediate(resolve));
const settle = async (n = 12) => { for (let i = 0; i < n; i += 1) await tick(); };

function element(tag = 'div') {
  return {
    tag, hidden: false, textContent: '', value: '', checked: false, disabled: false, className: '', href: '', target: '',
    children: [], listeners: {},
    addEventListener(name, callback) { this.listeners[name] = callback; },
    appendChild(child) { this.children.push(child); return child; },
    set textContentProxy(v) { this.textContent = v; },
  };
}
// Clearing textContent of a list clears its children (as the DOM does).
function list() {
  const e = element('ul');
  let text = '';
  Object.defineProperty(e, 'textContent', { get: () => text, set: (v) => { text = v; e.children = []; } });
  return e;
}

const elements = {};
for (const id of ['connection', 'scene-title', 'scene-depth', 'scene-note', 'transition', 'eye-state', 'playback-off', 'playback', 'play', 'time',
  'loop', 'seek', 'volume', 'volume-db', 'mute', 'audio-note', 'library-note', 'tracking', 'eye-z-mode', 'eye-z-note', 'gain-x', 'studio', 'message',
  'prev-scene', 'next-scene'])
  elements[`#${id}`] = element();
elements['#scenes'] = list();
elements['#surfaces'] = list();
elements['meta[name="madoverse-token"]'] = { content: 'tok-abc' };

let status = {
  scene: { pack_id: 'video_plane', title: 'clip.mkv', depth_level: 'D0', depth_window: false, warnings: [],
    transition: { phase: 'idle', pending: '', last_error: '' } },
  eye: { state: 'tracking' }, tracking: { enabled: true }, studio: { available: false, port: 8766 },
  viewpoint: { eye_z_mode_setting: 'auto', scene_z_mode: 'smoothed', scene_z_mode_source: 'geometry', scene_window_distance_m: 0.84,
    eye_z_ref_m: 0.8, render_time_extrapolation_ms: 100, gain: [1, 1.1, 1], edge_dim: 0.15, tracking_range: null },
  surfaces: [{ id: 'A', view_url: '/view/A' }, { id: 'B', view_url: '/view/B' }],
  playback: { playing: true, buffering: false, loop: true, content_time_ns: '61500000000', duration_ns: '9007199254740993',
    audio: { volume_db: -6, muted: false, state: 'running' } },
};
const scenes = {
  library_dir: '/lib',
  scenes: [
    { pack_id: 'foundation_lab', version: '1', title: 'foundation_lab', builtin: true, depth_level: '', depth_window: false, problem: '', active: false },
    { pack_id: 'window_lab', version: '1', title: 'window_lab', builtin: false, depth_level: 'D2', depth_window: true, problem: '', active: false },
    { pack_id: 'broken', version: '2', title: 'broken', builtin: false, depth_level: '', depth_window: false, problem: 'bad manifest', active: false },
  ],
};
const posts = [];
let failNext = null;
const context = {
  console, URLSearchParams, BigInt, Number, String, Math, JSON,
  setTimeout, clearTimeout, setInterval: () => 0,
  document: { querySelector: (s) => elements[s], createElement: (tag) => element(tag), createTextNode: (text) => ({ textContent: text }) },
  fetch: async (url, options = {}) => {
    if (options.method === 'POST') {
      posts.push({ url, token: options.headers['X-Madoverse-Token'], body: options.body });
      if (failNext) {
        const f = failNext;
        failNext = null;
        return { ok: false, status: f.status, json: async () => ({ error: f.error }) };
      }
      return { ok: true, status: 204 };
    }
    if (url === '/api/v1/status') return { ok: true, json: async () => status };
    if (url === '/api/v1/scenes') return { ok: true, json: async () => scenes };
    throw new Error(`unexpected GET ${url}`);
  },
};

(async () => {
  vm.createContext(context);
  vm.runInContext(source, context);
  await settle();

  // Status: scene, depth class (F14), time from string ns, audio, surfaces, Studio absent.
  assert.equal(elements['#scene-title'].textContent, 'clip.mkv');
  assert.equal(elements['#scene-depth'].textContent, '平面動画（奥行きなし）');
  assert.match(elements['#time'].textContent, /^1:01 \//);
  assert.equal(elements['#volume'].value, '-6');
  assert.equal(elements['#surfaces'].children.length, 2);
  assert.match(elements['#studio'].textContent, /Studioが起動していません/);
  assert.equal(elements['#playback'].hidden, false);

  // Library: active and unreadable packs cannot be activated; window_lab can.
  const items = elements['#scenes'].children;
  assert.equal(items.length, 3);
  const button = (i) => items[i].children[1];
  assert.equal(button(2).disabled, true, 'a pack with a problem is not activatable');
  await button(1).listeners.click();
  await settle();
  let p = posts.pop();
  assert.equal(p.url, '/api/v1/scenes/activate');
  assert.deepEqual(JSON.parse(p.body), { pack_id: 'window_lab', version: 1 });
  assert.equal(p.token, 'tok-abc');
  assert.match(elements['#message'].textContent, /window_lab/);
  await button(0).listeners.click();
  await settle();
  assert.deepEqual(JSON.parse(posts.pop().body), { pack_id: 'foundation_lab' }, 'the built-in scene is chosen by id only');
  // Previous / next in the library's order (unreadable packs skipped, wrapping round).
  await elements['#next-scene'].listeners.click();
  await settle();
  assert.deepEqual(JSON.parse(posts.pop().body), { pack_id: 'window_lab', version: 1 }, 'next after the first');
  await elements['#prev-scene'].listeners.click();
  await settle();
  assert.deepEqual(JSON.parse(posts.pop().body), { pack_id: 'window_lab', version: 1 }, 'previous wraps round the two usable scenes');

  // Playback: pause (while playing), volume, mute, loop, seek.
  await elements['#play'].listeners.click();
  await settle();
  assert.equal(posts.pop().url, '/api/v1/playback?action=pause');
  elements['#volume'].value = '-12';
  await elements['#volume'].listeners.change({ target: elements['#volume'] });
  assert.equal(posts.pop().url, '/api/v1/playback?volume_db=-12');
  await elements['#mute'].listeners.change({ target: { checked: true } });
  assert.equal(posts.pop().url, '/api/v1/playback?mute=1');
  await elements['#loop'].listeners.change({ target: { checked: false } });
  assert.equal(posts.pop().url, '/api/v1/playback?loop=0');
  status = { ...status, playback: { ...status.playback, duration_ns: '4000000000' } };
  context.status = status;
  await settle();

  // Tracking off: a JSON body, the token; then the status says so.
  await elements['#tracking'].listeners.change({ target: { checked: false } });
  await settle();
  p = posts.find((x) => x.url === '/api/v1/tracking');
  assert.deepEqual(JSON.parse(p.body), { enabled: false });
  assert.ok(posts.every((x) => x.token === 'tok-abc'), 'every command carries the session token');

  // Depth-axis mode (SPEC 10.6): the setting and the scene's own mode are shown; a change is sent as JSON.
  assert.equal(elements['#eye-z-mode'].value, 'auto');
  assert.match(elements['#eye-z-note'].textContent, /弱めに追う.*0\.84 m/);
  await elements['#eye-z-mode'].listeners.change({ target: { value: 'fixed' } });
  await settle();
  p = posts.find((x) => x.url === '/api/v1/viewpoint');
  assert.deepEqual(JSON.parse(p.body), { eye_z_mode: 'fixed' });
  assert.equal(p.token, 'tok-abc');

  // Viewpoint gain (SPEC 10.5): horizontal only, the other axes kept.
  assert.equal(elements['#gain-x'].value, '1');
  await elements['#gain-x'].listeners.change({ target: { value: '1.4' } });
  await settle();
  p = posts.filter((x) => x.url === '/api/v1/viewpoint').pop();
  assert.deepEqual(JSON.parse(p.body), { gain: [1.4, 1.1, 1] });

  // A refused command shows its reason.
  failNext = { status: 409, error: 'the current scene has no video or audio' };
  await elements['#play'].listeners.click();
  await settle();
  assert.match(elements['#message'].textContent, /no video or audio/);

  // A scene without media hides the playback controls; a D2 pack shows its depth.
  status = { ...status, playback: undefined, scene: { ...status.scene, title: 'window_lab', depth_level: 'D2', depth_window: true } };
  context.fetch = async (url) => ({ ok: true, json: async () => (url === '/api/v1/status' ? status : scenes) });
  vm.runInContext(source, context);
  await settle();
  assert.equal(elements['#playback'].hidden, true);
  assert.equal(elements['#playback-off'].hidden, false);
  assert.equal(elements['#scene-depth'].textContent, '奥行きあり D2');
  console.log('madoverse control client: mocked DOM checks passed (status, library, activate, previous/next, playback, volume, mute, loop, tracking, depth axis, gain, token, errors)');
  process.exit(0);
})().catch((error) => {
  console.error('madoverse control client FAILED:', error);
  process.exit(1);
});

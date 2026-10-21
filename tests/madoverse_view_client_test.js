// Madoverse surface page under a mocked DOM and fetch (SPEC 13.3, T25 client part): one request
// in flight, header checks against the manifest, 410 and epoch changes, resize discarding a
// decode in progress, excluded surfaces, stale-display watchdog, reconnect, string identifiers.
// Fullscreen, native JPEG decoding and the physical display are not exercised here.
'use strict';
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');

const source = fs.readFileSync(path.join(__dirname, '..', 'web', 'madoverse', 'view.js'), 'utf8');
const tick = () => new Promise((resolve) => setImmediate(resolve));
const settle = async (n = 8) => { for (let i = 0; i < n; i += 1) await tick(); };
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function element() {
  return {
    style: {}, hidden: false, textContent: '', checked: false, width: 0, height: 0, listeners: {},
    addEventListener(name, callback) { this.listeners[name] = callback; },
    classList: { toggle() {} },
    getBoundingClientRect() { return { left: 0, top: 0, width: 800, height: 533 }; },
  };
}

function headers(map) {
  const lower = Object.fromEntries(Object.entries(map).map(([k, v]) => [k.toLowerCase(), v]));
  return { get: (name) => (name.toLowerCase() in lower ? lower[name.toLowerCase()] : null) };
}

function manifest(epoch, id, { generation = '1', surfaces = ['A', 'B'], excluded = [], state = 'tracking', buffering = false, notice = '' } = {}) {
  return {
    server_epoch: epoch, frame_set_id: id, surface_set_generation: generation, eye: { state }, content: { buffering, notice },
    surfaces: surfaces.map((s) => ({ id: s, width: 960, height: 640, url: `/api/v1/frame-sets/${epoch}/${id}/${s}.jpg` })),
    excluded,
  };
}
const manifestResponse = (m) => ({ status: 200, ok: true, headers: headers({ 'X-Server-Epoch': m.server_epoch }), json: async () => m });
const idleResponse = (epoch) => ({ status: 204, ok: true, headers: headers({ 'X-Server-Epoch': epoch }) });
const goneResponse = () => ({ status: 410, ok: false, headers: headers({}) });
function imageResponse(m, id, overrides = {}) {
  return {
    status: 200, ok: true,
    headers: headers({ 'X-Server-Epoch': m.server_epoch, 'X-Frame-Set-Id': m.frame_set_id, 'X-Surface-Id': id,
      'X-Surface-Set-Generation': m.surface_set_generation, ...overrides }),
    blob: async () => ({ set: m.frame_set_id, surface: id }),
  };
}

const elements = {};
for (const id of ['image', 'state', 'notice', 'mouse-label', 'mouse', 'surface', 'start']) elements[`#${id}`] = element();
elements['meta[name="madoverse-token"]'] = { content: 'token-123' };
const draws = [];
elements['#image'].getContext = () => ({ drawImage(bitmap) { draws.push(bitmap); } });
const pending = [];
const posts = [];
const decodes = [];
let inflight = 0;
let maxInflight = 0;
let clock = 0;
const events = {};
const context = {
  console, URL, URLSearchParams, AbortController, setTimeout, clearTimeout,
  innerWidth: 1000, innerHeight: 600, devicePixelRatio: 1,
  performance: { now: () => clock },
  location: { pathname: '/view/A' },
  addEventListener: (name, callback) => { events[name] = callback; },
  document: {
    querySelector: (selector) => elements[selector], addEventListener() {}, documentElement: {},
    body: { classList: { toggle() {} } }, fullscreenElement: null,
  },
  createImageBitmap: (blob) => new Promise((resolve) => decodes.push({ blob, resolve })),
  fetch: (url, options = {}) => {
    if (options.method === 'POST') {
      posts.push({ url, token: (options.headers || {})['X-Madoverse-Token'] });
      return Promise.resolve({ ok: true });
    }
    if (url === '/api/v1/status') return Promise.resolve({ ok: true, json: async () => ({ mode: 'trajectory' }) });
    inflight += 1;
    maxInflight = Math.max(maxInflight, inflight);
    return new Promise((resolve, reject) => {
      pending.push({
        url,
        resolve: (r) => { inflight -= 1; resolve(r); },
        reject: (e) => { inflight -= 1; reject(e); },
      });
    });
  },
};

async function next() {
  for (let i = 0; i < 50 && pending.length === 0; i += 1) await tick();
  assert.ok(pending.length === 1, `exactly one request pending (got ${pending.length})`);
  return pending.shift();
}
const params = (url) => new URLSearchParams(url.split('?')[1]);

(async () => {
  vm.createContext(context);
  vm.runInContext(source, context);

  // 1. Manifest, then this surface's image of exactly that set, then the draw.
  let request = await next();
  assert.ok(request.url.startsWith('/api/v1/frame-sets/latest?'));
  assert.equal(params(request.url).get('after'), '0');
  assert.equal(params(request.url).get('epoch'), '');
  const m5 = manifest('e1', '5');
  request.resolve(manifestResponse(m5));
  request = await next();
  assert.equal(request.url, '/api/v1/frame-sets/e1/5/A.jpg');
  request.resolve(imageResponse(m5, 'A'));
  await settle();
  assert.equal(decodes.length, 1);
  decodes.shift().resolve({ set: '5', close() {} });
  await settle();
  assert.equal(draws.length, 1);
  assert.equal(draws[0].set, '5');
  assert.equal(elements['#state'].textContent, '組 5');

  // 2. Nothing newer: 204 keeps the position.
  request = await next();
  assert.equal(params(request.url).get('after'), '5');
  assert.equal(params(request.url).get('epoch'), 'e1');
  request.resolve(idleResponse('e1'));

  // 3. Headers that do not match the manifest are never drawn.
  request = await next();
  const m6 = manifest('e1', '6');
  request.resolve(manifestResponse(m6));
  request = await next();
  request.resolve(imageResponse(m6, 'A', { 'X-Frame-Set-Id': '5' }));
  await settle();
  assert.equal(decodes.length, 0, 'mismatched image is not decoded');
  assert.equal(draws.length, 1);

  // 4. An expired set (410): no draw, the next manifest is fetched.
  request = await next();
  assert.equal(params(request.url).get('after'), '6');
  const m7 = manifest('e1', '7');
  request.resolve(manifestResponse(m7));
  request = await next();
  request.resolve(goneResponse());
  request = await next();
  assert.ok(request.url.startsWith('/api/v1/frame-sets/latest?'));
  assert.equal(params(request.url).get('after'), '7');

  // 5. A resize while decoding discards that decode.
  const m8 = manifest('e1', '8');
  request.resolve(manifestResponse(m8));
  request = await next();
  request.resolve(imageResponse(m8, 'A'));
  await settle();
  assert.equal(decodes.length, 1);
  context.innerWidth = 1400;
  events.resize();
  decodes.shift().resolve({ set: '8', close() {} });
  await settle();
  assert.equal(draws.length, 1, 'decode started before the resize is not drawn');

  // 6. A restarted server (new epoch): position resets; large ids stay exact strings.
  request = await next();
  request.resolve(idleResponse('e2'));
  request = await next();
  assert.equal(params(request.url).get('epoch'), 'e2');
  assert.equal(params(request.url).get('after'), '0');
  const big = manifest('e2', '9007199254740993', { generation: '3' });
  request.resolve(manifestResponse(big));
  request = await next();
  assert.equal(request.url, '/api/v1/frame-sets/e2/9007199254740993/A.jpg');
  request.resolve(imageResponse(big, 'A'));
  await settle();
  decodes.shift().resolve({ set: big.frame_set_id, close() {} });
  await settle();
  assert.equal(draws.length, 2);
  request = await next();
  assert.equal(params(request.url).get('after'), '9007199254740993', 'identifier kept as an exact string');

  // 6b. The Window's notice of the moment (SPEC 14.1) is shown with the picture; an eye message comes first.
  const noted = manifest('e2', '9007199254740994', { notice: '取込が終わりました。コントロールでプレビューを確認できます' });
  request.resolve(manifestResponse(noted));
  request = await next();
  request.resolve(imageResponse(noted, 'A'));
  await settle();
  decodes.shift().resolve({ set: noted.frame_set_id, close() {} });
  await settle();
  assert.equal(elements['#notice'].textContent, '取込が終わりました。コントロールでプレビューを確認できます');
  request = await next();
  const both = manifest('e2', '9007199254740995', { notice: 'カメラにつながりました', state: 'outside_eyebox' });
  request.resolve(manifestResponse(both));
  request = await next();
  request.resolve(imageResponse(both, 'A'));
  await settle();
  decodes.shift().resolve({ set: both.frame_set_id, close() {} });
  await settle();
  assert.match(elements['#notice'].textContent, /観察範囲の外です/, 'the eye message comes first');
  request = await next();

  // 7. This surface excluded from the set: the reason is shown, no image request.
  request.resolve(manifestResponse(manifest('e2', '9007199254740996', { surfaces: ['B'], excluded: [{ id: 'A', reason: 'Eye is behind or too close to this surface' }] })));
  await settle();
  assert.match(elements['#notice'].textContent, /Eye is behind/);
  request = await next();
  assert.ok(request.url.startsWith('/api/v1/frame-sets/latest?'));

  // 8. No new set for more than 1.5 s: the stale-display notice.
  clock += 2000;
  request.resolve(idleResponse('e2'));
  await settle();
  assert.equal(elements['#notice'].textContent, '表示の更新が止まっています');

  // 9. A network failure: reconnect state, then a new attempt after a pause.
  request = await next();
  request.reject(new Error('connection refused'));
  await settle();
  assert.equal(elements['#state'].textContent, '接続待ち');
  await sleep(600);
  request = await next();
  assert.ok(request.url.startsWith('/api/v1/frame-sets/latest?'));

  // The viewport was reported after layout, and at most one request was ever in flight.
  assert.ok(posts.some((p) => p.url.startsWith('/api/v1/viewport/A?')), 'viewport reported');
  assert.ok(posts.every((p) => p.token === 'token-123'), 'every POST carries the session token of the page');
  assert.equal(maxInflight, 1);
  console.log('madoverse view client: mocked DOM checks passed (manifest/image order, header check, 410, epoch, resize, notices, excluded, stale, reconnect)');
  process.exit(0);
})().catch((error) => {
  console.error('madoverse view client FAILED:', error);
  process.exit(1);
});

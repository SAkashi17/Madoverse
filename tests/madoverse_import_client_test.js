// Madoverse control page, import part, under a mocked DOM and fetch (SPEC 2.1, 5.0, 7.2; T46 page
// part, T51 token part): hidden while the Studio is down, candidates, the rights confirmation,
// starting an import, decisions (numbers, a photo's projection, failed image checks), the preview
// with quality numbers (image checks and procedural motion of photos), approval then activation,
// library favourites and trash, the session token on every command.
'use strict';
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');

const source = fs.readFileSync(path.join(__dirname, '..', 'web', 'madoverse', 'import.js'), 'utf8');
const settle = async (n = 20) => { for (let i = 0; i < n; i += 1) await new Promise((r) => setImmediate(r)); };

function element(tag = 'div') {
  const e = {
    tag, hidden: false, value: '', checked: false, disabled: false, className: '', src: '', alt: '', type: '', step: '',
    children: [], listeners: {},
    addEventListener(name, callback) { this.listeners[name] = callback; },
    appendChild(child) { this.children.push(child); return child; },
  };
  let text = '';
  Object.defineProperty(e, 'textContent', { get: () => text, set: (v) => { text = v; e.children = []; } });
  return e;
}
const elements = {};
for (const id of ['studio', 'import-ui', 'import-dir', 'candidates', 'import-form', 'import-file', 'rights', 'author', 'url', 'license', 'title',
  'loop-length', 'hfov', 'no-audio', 'projection', 'vfov', 'no-motion', 'scene-items', 'import-start', 'import-close', 'jobs', 'preview', 'preview-title', 'quality', 'sweep', 'preview-images',
  'approve', 'discard', 'library-edit', 'message']) elements[`#${id}`] = element();
elements['#license'].value = '自分で撮影';
elements['#loop-length'].value = '30';
elements['meta[name="madoverse-token"]'] = { content: 'tok-xyz' };

const find = (root, predicate) => {
  if (predicate(root)) return root;
  for (const c of root.children || []) {
    const hit = find(c, predicate);
    if (hit) return hit;
  }
  return null;
};
const buttonIn = (root, label) => find(root, (e) => e.tag === 'button' && e.textContent === label);

let studioUp = false;
const state = {
  candidates: { import_dir: '/home/u/Madoverse/import', candidates: [{ name: 'shore.mp4', size_bytes: 52000000, modified: 1, kind: 'video', jobs: [] }] },
  jobs: { jobs: [] },
  library: { packs: [{ pack_id: 'shore_abc123', versions: [1], title: 'Shore', favorite: false, trashed_at: null }] },
  status: { library: { trash_bytes: 0, free_bytes: 50 * 2 ** 30 } },
  'library/shore_abc123/1/items': { items: [
    { id: 'sea', kind: 'detected', enabled: true, area_ratio: 0.3, confidence: 0.9, motion: ['sea1'], sound: ['sea_bed'], candidates: [] }] },
  '/api/v1/status': { scene: { pack_id: 'shore_abc123', version: '1' } },
};
const posts = [];
const context = {
  console, Number, String, Math, JSON, Object, setTimeout, clearTimeout, setInterval: () => 0, clearInterval: () => {},
  document: { querySelector: (s) => elements[s], createElement: (tag) => element(tag), createTextNode: (t) => ({ textContent: t, children: [] }) },
  fetch: async (url, options = {}) => {
    if (options.method === 'POST') {
      posts.push({ url, token: options.headers['X-Madoverse-Token'], body: JSON.parse(options.body || '{}') });
      if (url.endsWith('/approve')) return { ok: true, status: 200, json: async () => ({ state: 'installed', result: { pack_id: 'shore_abc123', version: 2 } }) };
      return { ok: true, status: 200, json: async () => ({}) };
    }
    if (!studioUp) return { ok: false, status: 503, json: async () => ({ error: 'the Studio is not running' }) };
    const key = url.replace('/studio/api/v1/', '');
    if (state[key]) return { ok: true, status: 200, json: async () => state[key] };
    throw new Error(`unexpected GET ${url}`);
  },
};
const refresh = async () => { vm.runInContext(source, context); await settle(); };

(async () => {
  vm.createContext(context);
  // The Studio is down: the import part stays hidden (playback etc. are control.js and unaffected).
  await refresh();
  assert.equal(elements['#import-ui'].hidden, true);

  studioUp = true;
  await refresh();
  assert.equal(elements['#import-ui'].hidden, false);
  assert.equal(elements['#import-dir'].textContent, '/home/u/Madoverse/import');
  const candidate = elements['#candidates'].children[0];
  await buttonIn(candidate, '取り込む').listeners.click();
  assert.equal(elements['#import-form'].hidden, false);
  assert.equal(elements['#import-file'].textContent, 'shore.mp4');

  // Without the rights confirmation, or without author/URL, nothing is sent.
  await elements['#import-form'].listeners.submit({ preventDefault() {} });
  assert.equal(posts.length, 0);
  assert.match(elements['#message'].textContent, /確認/);
  elements['#rights'].checked = true;
  await elements['#import-form'].listeners.submit({ preventDefault() {} });
  assert.equal(posts.length, 0);
  elements['#author'].value = '自分';
  elements['#hfov'].value = '68';
  await elements['#import-form'].listeners.submit({ preventDefault() {} });
  await settle();
  let p = posts.pop();
  assert.equal(p.url, '/studio/api/v1/imports');
  assert.deepEqual(p.body, { candidate: 'shore.mp4', params: { loop_length_s: 30, hfov_deg: 68 },
    rights: { confirmed: true, author: '自分', url: '', license: '自分で撮影', origin: 'own_recording' } });
  assert.equal(elements['#import-form'].hidden, true);

  // A decision: the fields with their defaults, numbers sent back.
  state.jobs.jobs = [
    { id: 'j1', state: 'needs_decision', stage: 'I2', reason: '', source: { name: 'shore.mp4' },
      decision: { question: 'segment', fields: ['loop_length_s', 'segment_start_s'], message: '12 s only', defaults: { loop_length_s: 12, segment_start_s: 2 } } },
    { id: 'j2', state: 'preview_ready', stage: 'I7', reason: '', source: { name: 'pano.mp4' }, decision: {},
      result: { pack_id: 'shore_abc123', version: 2, title: 'Shore', depth_level: 'D2', loop_s: 10, hfov_deg: 65, hfov_source: 'estimated',
        seam_ssim: 0.991, quality: { coverage_ratio: 0.63, parallax_coverage_ratio: 0.63, inpainted_ratio: 0.21, outpainted_ratio: 0.5, depth_tiles: 2, depth_tile_disagreement: 0.082 },
        approximations: ['relative_depth', 'unmeasured_hfov', 'procedural_motion'], projection: 'cylindrical', motion_effects: ['clouds', 'sea1', 'trees0', 'trees1'],
        scene_items: [
          { id: 'sea', kind: 'detected', enabled: true, area_ratio: 0.25, confidence: 0.91, motion: ['sea1'], sound: ['sea_bed', 'waves'], candidates: [] },
          { id: 'birds', kind: 'derived', enabled: false, from: ['sea', 'sky'], motion: ['birds'], sound: ['bird_calls'], candidates: [] },
          { id: 'movers', kind: 'detected', enabled: false, area_ratio: 0.06, confidence: 0.8, motion: [], sound: [], candidates: ['video_patch'] },
        ],
        image_checks: { pass: false, checks: [{ name: 'resolution', state: 'fail', value: 10, threshold: 25 }, { name: 'exposure_clipping', state: 'pass', value: 0, threshold: 0.08 }] },
        previews: { p7: [{ name: 'center', surfaces: ['A', 'B'] }, { name: 'upper_left', surfaces: ['A', 'B'] }],
          sweep: [{ name: 'sweep0', surfaces: ['A', 'B'] }, { name: 'sweep1', surfaces: ['A', 'B'] }] } } },
    { id: 'j3', state: 'failed', stage: 'I2', reason: 'I2: no still segment of 10 s or more', source: { name: 'pan.mp4' }, decision: {} },
    { id: 'j4', state: 'needs_decision', stage: 'I4', reason: '', source: { name: 'wide.jpg' },
      decision: { question: 'projection', fields: ['projection', 'hfov_deg', 'vfov_deg'], message: 'which kind?',
        choices: { projection: ['perspective', 'cylindrical', 'equirectangular'] }, defaults: { projection: 'cylindrical', hfov_deg: 180, vfov_deg: 60 } } },
    { id: 'j5', state: 'needs_decision', stage: 'I4', reason: '', source: { name: 'small.jpg' },
      decision: { question: 'image', fields: [], message: 'does not pass', checks: [{ name: 'resolution', state: 'fail', value: 14.769, threshold: 25 }] } },
  ];
  await refresh();
  const jobs = elements['#jobs'].children;
  assert.match(jobs[0].children[0].textContent, /確認が必要/);
  assert.match(jobs[2].children[0].textContent, /失敗 I2: no still segment/);
  const inputs = [];
  find(jobs[0], (e) => { if (e.tag === 'input') inputs.push(e); return false; });
  assert.deepEqual(inputs.map((i) => i.value), ['12', '2']);
  inputs[0].value = '10.5';
  await buttonIn(jobs[0], '続ける').listeners.click();
  await settle();
  p = posts.pop();
  assert.equal(p.url, '/studio/api/v1/jobs/j1/decision');
  assert.deepEqual(p.body, { loop_length_s: 10.5, segment_start_s: 2 });
  // A photo's projection: a choice (sent as text) and numbers.
  const select = find(jobs[3], (e) => e.tag === 'select');
  assert.deepEqual(select.children.map((o) => [o.value, o.textContent]),
    [['perspective', '普通の写真'], ['cylindrical', '円筒パノラマ'], ['equirectangular', '360度パノラマ']]);
  assert.equal(select.value, 'cylindrical');
  await buttonIn(jobs[3], '続ける').listeners.click();
  await settle();
  assert.deepEqual(posts.pop().body, { projection: 'cylindrical', hfov_deg: 180, vfov_deg: 60 });
  // Failed image checks: shown with their measurements; going on sends no values.
  const shown = [];
  find(jobs[4], (e) => { if (e.tag === 'li' && e !== jobs[4]) shown.push(e.textContent); return false; });
  assert.deepEqual(shown, ['解像度（px/度）: 14.8（基準 25）']);
  await buttonIn(jobs[4], '続ける').listeners.click();
  await settle();
  p = posts.pop();
  assert.deepEqual([p.url, p.body], ['/studio/api/v1/jobs/j5/decision', {}]);

  // The preview: quality numbers, the P7 pictures, approval installs then switches the Window.
  await buttonIn(jobs[1], 'プレビュー').listeners.click();
  assert.equal(elements['#preview'].hidden, false);
  const quality = elements['#quality'].children.map((c) => c.textContent).join(' | ');
  assert.match(quality, /被覆率 63%/);
  assert.match(quality, /補完した画素 21%、外挿した画素 50%/);
  assert.match(quality, /画角は推定、動きは手続き的に付加/);
  assert.match(quality, /種類: 円筒パノラマ/);
  assert.match(quality, /奥行きのタイル 2 枚、重なりの食い違い 8%/);
  assert.match(quality, /画像の検査: 不合格のまま続行（解像度（px\/度） 10.0）/);
  assert.match(quality, /動き: 雲の流れ、波、木の揺れ/);
  // The confirmation list (SPEC 5.9): each element with what it brings, switchable.
  const rows = elements['#scene-items'].children;
  const rowText = (row) => find(row, (e) => e.tag === 'span').textContent;
  const rowBox = (row) => find(row, (e) => e.tag === 'input');
  assert.equal(rows.length, 3);
  assert.match(rowText(rows[0]), /海：面積 25%、確信度 91%：波・波の音・打ち寄せる波/);
  assert.equal(rowBox(rows[0]).checked, true);
  assert.equal(rowBox(rows[1]).checked, false);
  assert.match(rowText(rows[2]), /人・動物・車.*部分動画の候補/);
  assert.equal(rowBox(rows[2]).disabled, true, 'people are never moved: nothing to switch on');
  rowBox(rows[1]).checked = true;
  await rowBox(rows[1]).listeners.change();
  await settle();
  p = posts.pop();
  assert.deepEqual([p.url, p.body], ['/studio/api/v1/jobs/j2/items', { birds: true }]);
  assert.equal(elements['#preview-images'].children.length, 4);
  assert.equal(elements['#preview-images'].children[0].children[0].src, '/studio/api/v1/jobs/j2/preview/p7/center/A.png');
  assert.equal(elements['#sweep'].src, '/studio/api/v1/jobs/j2/preview/sweep/sweep0/A.png');
  await elements['#approve'].listeners.click();
  await settle();
  const activate = posts.pop(), approve = posts.pop();
  assert.equal(approve.url, '/studio/api/v1/jobs/j2/approve');
  assert.equal(activate.url, '/api/v1/scenes/activate');
  assert.deepEqual(activate.body, { pack_id: 'shore_abc123', version: 2 });
  assert.equal(elements['#preview'].hidden, true);

  // Library tidying.
  const pack = elements['#library-edit'].children[0];
  await buttonIn(pack, 'お気に入り').listeners.click();
  assert.deepEqual(posts.pop(), { url: '/studio/api/v1/library/shore_abc123/meta', token: 'tok-xyz', body: { favorite: true } });
  await buttonIn(pack, 'ゴミ箱へ').listeners.click();
  assert.equal(posts.pop().url, '/studio/api/v1/library/shore_abc123/trash');
  // The elements of an installed pack: switching one off is stored by the Studio, and the pack on
  // display is shown again so the change takes effect (SPEC 5.9, 14.1).
  await buttonIn(elements['#library-edit'].children[0], '要素').listeners.click();
  await settle();
  const opened = elements['#library-edit'].children[0];
  const box = find(opened, (e) => e.tag === 'input');
  assert.equal(box.checked, true);
  box.checked = false;
  await box.listeners.change();
  await settle();
  const activated = posts.pop(), switched = posts.pop();
  assert.deepEqual([switched.url, switched.body], ['/studio/api/v1/library/shore_abc123/1/items', { sea: false }]);
  assert.deepEqual([activated.url, activated.body], ['/api/v1/scenes/activate', { pack_id: 'shore_abc123', version: 1 }]);
  // Low on space (SPEC 14.5): the trash can be emptied now.
  state.status = { library: { trash_bytes: 300 * 2 ** 20, free_bytes: 2 * 2 ** 30 } };
  await refresh();
  const trashRow = elements['#library-edit'].children[1];
  assert.match(trashRow.children[0].textContent, /ゴミ箱 300 MB（空き 2.0 GB）/);
  await buttonIn(trashRow, 'ゴミ箱を空にする').listeners.click();
  await settle();
  assert.equal(posts.pop().url, '/studio/api/v1/library/trash/empty');

  assert.ok(posts.every((x) => x.token === 'tok-xyz'));
  console.log('madoverse import client: mocked DOM checks passed (Studio down, candidates, rights, import, decisions, preview, approve+activate, library, elements, trash, token)');
  process.exit(0);
})().catch((error) => {
  console.error('madoverse import client FAILED:', error);
  process.exit(1);
});

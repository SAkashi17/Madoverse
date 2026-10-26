'use strict';
// Madoverse control page, import part (SPEC 2.1, 5.0, 7.2): candidates in the import folder, the
// rights confirmation, job progress, decisions (loop length, the front of a 360 video, a photo's
// projection, a photo failing the image checks), the preview with its quality display (image
// checks and procedural motion included), approval (install, then switch the Window), and the library's
// trash and favourites. Everything goes through the Window's /studio/api/v1 relay with this page's
// session token; while the Studio is down the section stays hidden and nothing else is affected.
(() => {
  const $ = (selector) => document.querySelector(selector);
  const tokenMeta = $('meta[name="madoverse-token"]');
  const token = tokenMeta ? tokenMeta.content : '';
  const api = '/studio/api/v1';
  let chosen = null;        // candidate being imported
  let previewJob = null;    // job whose preview is open
  let sweepTimer = null;
  let available = false;

  const stateLabels = {
    queued: '待機中', running: '処理中', suspended: '再開待ち', needs_decision: '確認が必要', preview_ready: 'プレビュー確認待ち',
    installed: '登録済み', failed: '失敗', cancelled: '取消', discarded: '破棄', rejected: '取り込めません', expired: '期限切れ',
  };
  const stageLabels = { I1: '調査', I2: '区間選択', I3: '正規化', I4: '画角と向き', I5: '奥行き化・補完', I7: '検査・プレビュー' };
  const fieldLabels = {
    loop_length_s: 'ループの長さ（秒）', segment_start_s: '開始位置（秒）', front_azimuth_deg: '正面の方位（度、右が+）',
    projection: '写真の種類', hfov_deg: '水平画角（度）', vfov_deg: '垂直画角（度）', save_as: '残し方',
  };
  const projectionLabels = { perspective: '普通の写真', cylindrical: '円筒パノラマ', equirectangular: '360度パノラマ' };
  const choiceLabels = { ...projectionLabels, d0: '平面の動画として残す（D0、奥行きなし）', d2: '奥行き付き（開始位置を選び直す）' };
  const checkLabels = {
    resolution: '解像度（px/度）', horizon_tilt: '地平線の傾き（度）', sharpness_far: '遠景の鮮鋭度', sharpness_near: '近景の鮮鋭度',
    exposure_clipping: '白飛び・黒つぶれ', panorama_seam: '360度の左右端（SSIM）', near_people: '近くの人物', text: '文字',
  };
  const motionLabels = {
    clouds: '雲の流れ', shade: '雲の影', sea: '波', lake: 'さざ波', river: '流れ', waterfall: '滝の流れ', trees: '木の揺れ', plants: '草花の揺れ',
    birds: '鳥', daylight: '光の変化', haze: 'かすみ',
  };
  const itemLabels = {
    sky: '空・雲', sea: '海', lake: '湖・水面', river: '川', waterfall: '滝', trees: '木', plants: '草・植物・花', fire: '火', town: '町・通り',
    mountain: '山', beach: '砂浜', movers: '人・動物・車', birds: '鳥', mist: 'かすみ',
  };
  const soundLabels = {
    sea_bed: '波の音', lake_bed: '水音', river_bed: 'せせらぎ', waterfall_bed: '滝の音', leaves_bed: '葉ずれ', town_bed: '町のざわめき', fire_bed: '焚き火',
    wind_bed: '風', waves: '打ち寄せる波', bird_calls: '鳥の声', bell: '鐘',
  };
  const approximationLabels = {
    relative_depth: '奥行きは推定', assumed_depth_range: '距離の範囲は仮定', given_depth: '奥行きは与えられた値',
    inpainted_disocclusion: '隠れた所を補完', extrapolated_edges: '画面の外を外挿', static_depth: '奥行きは静止',
    extrapolated_directions: '横の窓は外挿', unmeasured_hfov: '画角は推定', direction_background_without_parallax: '横は視差のない方向背景',
    manual_layers: '層は手で修正', procedural_motion: '動きは手続き的に付加', segmented_elements: '空・水・植物は自動の領域分割',
    given_element_map: '空・水・植物は与えた地図', levelled_horizon: '地平線を水平に補正',
  };

  function message(text) {
    const box = $('#message');
    box.textContent = text;
    box.hidden = false;
    setTimeout(() => { box.hidden = true; }, 5000);
  }
  const percent = (v) => (typeof v === 'number' ? `${Math.round(v * 100)}%` : '—');

  async function get(path) {
    const response = await fetch(path, { cache: 'no-store' });
    if (response.status === 503) return null;
    if (!response.ok) throw new Error(`${response.status}`);
    return response.json();
  }
  async function post(path, body) {
    const response = await fetch(path, {
      method: 'POST', cache: 'no-store',
      headers: { 'X-Madoverse-Token': token, 'Content-Type': 'application/json' },
      body: JSON.stringify(body || {}),
    });
    let data = null;
    try { data = await response.json(); } catch (_) { /* no body */ }
    if (!response.ok) {
      message(`できませんでした: ${(data && data.error) || response.status}`);
      return null;
    }
    return data || {};
  }

  function button(text, onClick, disabled = false) {
    const b = document.createElement('button');
    b.type = 'button';
    b.textContent = text;
    b.disabled = disabled;
    b.addEventListener('click', onClick);
    return b;
  }
  function item(...children) {
    const li = document.createElement('li');
    for (const c of children) li.appendChild(typeof c === 'string' ? document.createTextNode(c) : c);
    return li;
  }
  function text(tag, value) {
    const e = document.createElement(tag);
    e.textContent = value;
    return e;
  }

  // ---- candidates and the import form ----
  function renderCandidates(data) {
    $('#import-dir').textContent = data.import_dir;
    const list = $('#candidates');
    list.textContent = '';
    if (!data.candidates.length) list.appendChild(item(text('span', '取込候補はありません')));
    for (const c of data.candidates) {
      const busy = c.jobs.some((j) => !['installed', 'failed', 'cancelled', 'discarded', 'rejected', 'expired'].includes(j.state));
      const size = `${(c.size_bytes / 1e6).toFixed(1)} MB`;
      list.appendChild(item(text('span', `${c.name}（${c.kind === 'photo' ? '写真' : '動画'}、${size}）`),
        button(busy ? '取込中' : '取り込む', () => openForm(c), busy)));
    }
  }
  function openForm(candidate) {
    chosen = candidate;
    $('#import-file').textContent = candidate.name;
    $('#rights').checked = false;
    $('#import-form').hidden = false;
  }
  async function submitImport(event) {
    if (event && event.preventDefault) event.preventDefault();
    if (!chosen) return;
    if (!$('#rights').checked) { message('素材を使ってよいことを確認してください'); return; }
    const author = $('#author').value.trim(), url = $('#url').value.trim(), license = $('#license').value.trim();
    if (!author && !url) { message('撮影者・作者か出典URLを入れてください'); return; }
    const params = {};
    if ($('#title').value.trim()) params.title = $('#title').value.trim();
    if (chosen.kind !== 'photo') params.loop_length_s = Number($('#loop-length').value || 30);
    if ($('#hfov').value) params.hfov_deg = Number($('#hfov').value);
    if ($('#no-audio').checked) params.audio = 'none';
    if (chosen.kind === 'photo') {
      if ($('#projection').value) params.projection = $('#projection').value;
      if ($('#vfov').value) params.vfov_deg = Number($('#vfov').value);
      if ($('#no-motion').checked) params.motion = false;
      // A photo as it is, far away (the default since 2026-10-26), or with its depth estimated.
      params.photo_depth = $('#photo-depth') ? $('#photo-depth').value : 'flat';
    }
    const job = await post(`${api}/imports`, {
      candidate: chosen.name, params,
      rights: { confirmed: true, author, url, license, origin: license === '自分で撮影' ? 'own_recording' : 'licensed' },
    });
    if (job) {
      message(`${chosen.name} の取込を始めました`);
      $('#import-form').hidden = true;
      chosen = null;
      refresh();
    }
  }

  // ---- jobs ----
  function decisionFields(job) {
    const box = document.createElement('div');
    box.className = 'fields';
    box.appendChild(text('span', job.decision.message || ''));
    const inputs = {};
    const choices = job.decision.choices || {};
    for (const field of job.decision.fields || []) {
      const label = text('label', `${fieldLabels[field] || field} `);
      let input;
      if (choices[field]) {
        input = document.createElement('select');
        for (const choice of choices[field]) {
          const option = text('option', choiceLabels[choice] || choice);
          option.value = choice;
          input.appendChild(option);
        }
      } else {
        input = document.createElement('input');
        input.type = 'number';
        input.step = '0.1';
      }
      const d = (job.decision.defaults || {})[field];
      input.value = d === undefined ? '' : String(d);
      label.appendChild(input);
      inputs[field] = input;
      box.appendChild(label);
    }
    // Failed image checks: what was measured against what, before the user goes on or cancels.
    if ((job.decision.checks || []).length) {
      const list = document.createElement('ul');
      for (const c of job.decision.checks) list.appendChild(text('li', `${checkLabels[c.name] || c.name}: ${Number(c.value).toPrecision(3)}（基準 ${c.threshold}）`));
      box.appendChild(list);
    }
    box.appendChild(button('続ける', async () => {
      const values = {};
      for (const [field, input] of Object.entries(inputs))
        if (input.value !== '') values[field] = choices[field] ? input.value : Number(input.value);
      if (await post(`${api}/jobs/${job.id}/decision`, values)) refresh();
    }));
    return box;
  }

  function renderJobs(data) {
    const list = $('#jobs');
    list.textContent = '';
    if (!data.jobs.length) list.appendChild(item(text('span', 'ジョブはありません')));
    for (const job of data.jobs) {
      let line = `${job.source.name}：${stateLabels[job.state] || job.state}`;
      if (['running', 'suspended'].includes(job.state)) line += `（${stageLabels[job.stage] || job.stage}）`;
      if (job.reason && ['failed', 'cancelled', 'rejected', 'suspended'].includes(job.state)) line += ` ${job.reason}`;
      const li = item(text('span', line));
      if (['queued', 'running', 'suspended', 'needs_decision'].includes(job.state))
        li.appendChild(button('取消', async () => { if (await post(`${api}/jobs/${job.id}/cancel`)) refresh(); }));
      if (job.state === 'needs_decision') li.appendChild(decisionFields(job));
      if (job.state === 'preview_ready') li.appendChild(button('プレビュー', () => openPreview(job)));
      if (job.state === 'installed' && job.result && job.result.pack_id)
        li.appendChild(button('表示', () => activate(job.result.pack_id, job.result.version)));
      list.appendChild(li);
    }
    if (previewJob && !data.jobs.some((j) => j.id === previewJob.id && j.state === 'preview_ready')) closePreview();
  }

  // ---- the confirmation list (SPEC 5.9 step 6): every element with its motion and sound, On/Off ----
  function renderItems(job) {
    const list = $('#scene-items');
    if (!list) return;
    renderItemRows(list, (job.result && job.result.scene_items) || [], (it, want) => post(`${api}/jobs/${job.id}/items`, { [it.id]: want }));
  }

  // Rows of elements with a switch each; toggle(item, wanted) answers whether the change was made.
  function renderItemRows(list, items, toggle) {
    list.textContent = '';
    for (const it of items) {
      const li = document.createElement('li');
      const label = document.createElement('label');
      const box = document.createElement('input');
      box.type = 'checkbox';
      box.checked = !!it.enabled;
      const nothing = !(it.motion || []).length && !(it.sound || []).length;
      box.disabled = nothing;
      box.addEventListener('change', async () => {
        const want = box.checked;
        if (await toggle(it, want)) it.enabled = want;
        else box.checked = !want;
      });
      label.appendChild(box);
      const parts = [itemLabels[it.id] || it.id];
      if (it.kind === 'detected') parts.push(`面積 ${percent(it.area_ratio)}、確信度 ${percent(it.confidence)}`);
      const what = [...(it.motion || []).map((m) => motionLabels[m.replace(/[0-9]+$/, '')] || m), ...(it.sound || []).map((s) => soundLabels[s] || s)];
      if (what.length) parts.push(`${[...new Set(what)].join('・')}`);
      if ((it.candidates || []).includes('video_patch')) parts.push('部分動画の候補');
      if (nothing && !(it.candidates || []).length) parts.push('動き・音なし');
      label.appendChild(text('span', ` ${parts.join('：')}`));
      li.appendChild(label);
      list.appendChild(li);
    }
  }

  // ---- preview and approval ----
  function openPreview(job) {
    previewJob = job;
    const r = job.result;
    $('#preview-title').textContent = `${r.title}（${r.depth_level}、ループ ${r.loop_s ? r.loop_s.toFixed(1) + ' 秒' : 'なし'}）`;
    const quality = $('#quality');
    quality.textContent = '';
    const q = r.quality || {};
    const lines = [
      `被覆率 ${percent(q.coverage_ratio)}（視差あり ${percent(q.parallax_coverage_ratio)}）`,
      `補完した画素 ${percent(q.inpainted_ratio)}、外挿した画素 ${percent(q.outpainted_ratio)}`,
      `水平画角 ${Number(r.hfov_deg).toFixed(1)}°（${{ metadata: 'メタデータ', user: '入力', estimated: '推定', specified: '指定' }[r.hfov_source] || r.hfov_source}）`,
      `近似: ${(r.approximations || []).map((a) => approximationLabels[a] || a).join('、') || 'なし'}`,
    ];
    if (r.seam_ssim) lines.push(`ループの継ぎ目 SSIM ${Number(r.seam_ssim).toFixed(3)}`);
    if (r.projection && r.projection !== 'perspective') lines.push(`種類: ${projectionLabels[r.projection] || r.projection}`);
    // T41 (image): kept for the record; the threshold is decided later on real material.
    if (q.depth_tiles > 1) lines.push(`奥行きのタイル ${q.depth_tiles} 枚、重なりの食い違い ${percent(q.depth_tile_disagreement)}`);
    if (r.image_checks) {
      const failed = (r.image_checks.checks || []).filter((c) => c.state === 'fail');
      lines.push(failed.length
        ? `画像の検査: 不合格のまま続行（${failed.map((c) => `${checkLabels[c.name] || c.name} ${Number(c.value).toPrecision(3)}`).join('、')}）`
        : '画像の検査: 合格');
    }
    if (r.motion_effects) {
      const names = r.motion_effects.map((id) => motionLabels[id.replace(/[0-9]+$/, '')] || id);
      lines.push(`動き: ${[...new Set(names)].join('、') || 'なし'}`);
    }
    for (const l of lines) quality.appendChild(text('li', l));
    renderItems(job);
    const grid = $('#preview-images');
    grid.textContent = '';
    for (const point of (r.previews && r.previews.p7) || []) {
      for (const surface of point.surfaces) {
        const figure = document.createElement('figure');
        const img = document.createElement('img');
        img.src = `${api}/jobs/${job.id}/preview/p7/${point.name}/${surface}.png`;
        img.alt = `${point.name} ${surface}`;
        figure.appendChild(img);
        figure.appendChild(text('figcaption', `${point.name} / 面 ${surface}`));
        grid.appendChild(figure);
      }
    }
    const sweep = (r.previews && r.previews.sweep) || [];
    let frame = 0;
    clearInterval(sweepTimer);
    if (sweep.length) {
      const surface = sweep[0].surfaces[0];
      const show = () => {
        // There and back: a short movie of the eye moving left and right.
        const n = sweep.length, k = frame % (2 * n - 2), i = k < n ? k : 2 * n - 2 - k;
        $('#sweep').src = `${api}/jobs/${job.id}/preview/sweep/${sweep[i].name}/${surface}.png`;
        frame += 1;
      };
      show();
      sweepTimer = setInterval(show, 160);
    }
    $('#preview').hidden = false;
  }
  function closePreview() {
    clearInterval(sweepTimer);
    previewJob = null;
    $('#preview').hidden = true;
  }
  async function activate(packId, version) {
    const response = await fetch('/api/v1/scenes/activate', {
      method: 'POST', cache: 'no-store',
      headers: { 'X-Madoverse-Token': token, 'Content-Type': 'application/json' },
      body: JSON.stringify({ pack_id: packId, version: Number(version) }),
    });
    if (response.ok) message(`${packId} に切り替えています`);
    else message(`切り替えられませんでした: ${response.status}`);
  }
  async function approve() {
    if (!previewJob) return;
    const job = await post(`${api}/jobs/${previewJob.id}/approve`);
    if (job && job.result) {
      closePreview();
      await activate(job.result.pack_id, job.result.version);
      refresh();
    }
  }
  async function discard() {
    if (!previewJob) return;
    if (await post(`${api}/jobs/${previewJob.id}/discard`)) {
      closePreview();
      refresh();
    }
  }

  // ---- library tidying (the Studio writes library.json; SPEC 7.2) ----
  let openItems = null; // pack whose element list is open: its rows survive the periodic refresh
  function renderLibrary(data, studioStatus) {
    const list = $('#library-edit');
    list.textContent = '';
    for (const pack of data.packs) {
      const label = `${pack.trashed_at ? '🗑 ' : ''}${pack.favorite ? '★ ' : ''}${pack.title}（版 ${pack.versions.join(', ')}）`;
      const li = item(text('span', label));
      li.appendChild(button(pack.favorite ? 'お気に入りを外す' : 'お気に入り', async () => {
        if (await post(`${api}/library/${pack.pack_id}/meta`, { favorite: !pack.favorite })) refresh();
      }));
      li.appendChild(pack.trashed_at
        ? button('元に戻す', async () => { if (await post(`${api}/library/${pack.pack_id}/restore`)) refresh(); })
        : button('ゴミ箱へ', async () => { if (await post(`${api}/library/${pack.pack_id}/trash`)) refresh(); }));
      // The elements of an imported photo (SPEC 5.9, 14.1): On/Off, applied when the scene is shown.
      const version = pack.versions[pack.versions.length - 1];
      li.appendChild(button('要素', async () => {
        if (openItems && openItems.pack === pack.pack_id) { openItems = null; refresh(); return; }
        const answer = await get(`${api}/library/${pack.pack_id}/${version}/items`);
        if (!answer) return;
        if (!answer.items.length) { message(`${pack.title}: 要素の一覧はありません（写真の取込で作られます）`); return; }
        openItems = { pack: pack.pack_id, version, items: answer.items };
        refresh();
      }));
      if (openItems && openItems.pack === pack.pack_id) {
        const rows = document.createElement('ul');
        rows.className = 'items';
        renderItemRows(rows, openItems.items, async (it, want) => {
          if (!(await post(`${api}/library/${pack.pack_id}/${version}/items`, { [it.id]: want }))) return false;
          // Shown now: show it again so the change is heard and seen (0.5 s fade).
          const status = await get('/api/v1/status');
          if (status && status.scene && status.scene.pack_id === pack.pack_id) await activate(pack.pack_id, status.scene.version || version);
          return true;
        });
        li.appendChild(rows);
      }
      list.appendChild(li);
    }
    // Space (SPEC 14.5): the trash can be emptied now (never the scene on display).
    const lib = studioStatus && studioStatus.library;
    if (lib && lib.trash_bytes > 0) {
      const li = item(text('span', `ゴミ箱 ${(lib.trash_bytes / 2 ** 20).toFixed(0)} MB（空き ${(lib.free_bytes / 2 ** 30).toFixed(1)} GB）`));
      li.appendChild(button('ゴミ箱を空にする', async () => {
        const done = await post(`${api}/library/trash/empty`);
        if (done) { message(`${(done.freed_bytes / 2 ** 20).toFixed(0)} MB 空けました`); refresh(); }
      }));
      list.appendChild(li);
    }
  }

  async function refresh() {
    try {
      const candidates = await get(`${api}/candidates`);
      available = candidates !== null;
      $('#import-ui').hidden = !available;
      if (!available) { closePreview(); return; }
      renderCandidates(candidates);
      const jobs = await get(`${api}/jobs`);
      if (jobs) renderJobs(jobs);
      const library = await get(`${api}/library`);
      if (library) renderLibrary(library, await get(`${api}/status`));
    } catch (_) {
      $('#import-ui').hidden = true; // the Window answers again soon; nothing else depends on this
    }
  }

  $('#import-form').addEventListener('submit', submitImport);
  $('#import-close').addEventListener('click', () => { $('#import-form').hidden = true; chosen = null; });
  $('#approve').addEventListener('click', approve);
  $('#discard').addEventListener('click', discard);
  refresh();
  setInterval(refresh, 2000);
})();

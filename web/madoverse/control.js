'use strict';
// Madoverse control page (SPEC 14.1, F26, T31): scene choice from the library, playback, volume,
// tracking on/off and the surface pages. It reads /api/v1/status and /api/v1/scenes and sends
// commands with this page's session token (SPEC 7.2). Import lives in import.js; while the Studio
// is down, playback, switching and tracking keep working.
(() => {
  const $ = (selector) => document.querySelector(selector);
  const tokenMeta = $('meta[name="madoverse-token"]');
  const token = tokenMeta ? tokenMeta.content : '';
  let status = null;
  let seeking = false;
  let messageTimer = null;

  function message(text) {
    const box = $('#message');
    box.textContent = text;
    box.hidden = false;
    clearTimeout(messageTimer);
    messageTimer = setTimeout(() => { box.hidden = true; }, 4000);
  }

  async function send(path, body) {
    const options = { method: 'POST', cache: 'no-store', headers: { 'X-Madoverse-Token': token } };
    if (body !== undefined) {
      options.headers['Content-Type'] = 'application/json';
      options.body = JSON.stringify(body);
    }
    const response = await fetch(path, options);
    if (!response.ok) {
      let reason = `${response.status}`;
      try { reason = (await response.json()).error || reason; } catch (_) { /* no body */ }
      message(`できませんでした: ${reason}`);
      return null;
    }
    return response;
  }
  const playback = (params) => send(`/api/v1/playback?${new URLSearchParams(params)}`);

  // ns values arrive as strings (they may exceed Number precision); display needs only seconds.
  const seconds = (ns) => Number(BigInt(ns || '0') / 1000000n) / 1000;
  const clock = (s) => `${Math.floor(s / 60)}:${String(Math.floor(s % 60)).padStart(2, '0')}`;

  function depthLabel(scene) {
    if (scene.depth_window) return { text: `奥行きあり ${scene.depth_level}`, depth: true };
    if (scene.depth_level === 'D0') return { text: scene.representation === 'planar_image' ? '写真（奥行きなし）' : '平面動画（奥行きなし）', depth: false };
    if (scene.depth_level === 'D1') return { text: '全方位（並進の奥行きなし）', depth: false };
    return { text: '基準シーン', depth: false };
  }

  const zModes = { fixed: '固定', smoothed: '弱めに追う', tracked: 'そのまま追う' };
  const eyeStates = {
    tracking: '追跡中', holding: '直前の視点を保持', outside_eyebox: '観察範囲の外', unacquired: '顔を探しています',
    waiting: '追跡を待っています', recovering: '復帰中',
  };

  function renderStatus(s) {
    status = s;
    const scene = s.scene;
    $('#scene-title').textContent = scene.title;
    const depth = depthLabel(scene);
    const badge = $('#scene-depth');
    badge.textContent = depth.text;
    badge.className = depth.depth ? 'badge depth' : 'badge';
    $('#scene-note').textContent = scene.warnings && scene.warnings.length ? `注意: ${scene.warnings.join(' / ')}` : '';
    const t = scene.transition;
    $('#transition').textContent = t.phase !== 'idle' ? `切替中: ${t.pending || scene.pack_id}` : (t.last_error ? `切替できませんでした: ${t.last_error}` : '');
    const eye = eyeStates[s.eye.state] || s.eye.state;
    $('#eye-state').textContent = s.tracking.enabled ? eye : '追跡オフ（基準の眼の位置）';
    $('#tracking').checked = s.tracking.enabled;
    if (s.viewpoint) {
      // SPEC 10.6: the user's setting; auto follows the scene (its pack, or its geometry).
      const v = s.viewpoint;
      $('#eye-z-mode').value = v.eye_z_mode_setting;
      const source = { pack: '風景パックの指定', geometry: '窓から一番近い物までの距離', builtin: '基本画面' }[v.scene_z_mode_source] || v.scene_z_mode_source;
      const distance = typeof v.scene_window_distance_m === 'number' ? `、${v.scene_window_distance_m.toFixed(2)} m` : '';
      $('#eye-z-note').textContent = `この風景の自動設定: ${zModes[v.scene_z_mode] || v.scene_z_mode}（${source}${distance}）`;
      if (Array.isArray(v.gain)) $('#gain-x').value = String(v.gain[0]);
    }
    const p = s.playback;
    $('#playback').hidden = !p;
    $('#playback-off').hidden = Boolean(p);
    if (p) {
      $('#play').textContent = p.playing ? '一時停止' : '再生';
      const now = seconds(p.content_time_ns), total = seconds(p.duration_ns);
      // A pack with motion but no video or sound has a clock only: no length to seek in (SPEC F55).
      $('#seek').hidden = Boolean(p.clock_only);
      $('#time').textContent = p.clock_only ? '動き（画像の風景）' : `${clock(now)} / ${clock(total)}${p.buffering ? '（読み込み中）' : ''}`;
      if (!seeking && total > 0 && !p.clock_only) $('#seek').value = String(Math.round((now / total) * 1000));
      $('#loop').checked = p.loop;
      if (p.audio) {
        $('#volume').value = String(p.audio.volume_db);
        $('#volume-db').textContent = `${p.audio.volume_db} dB`;
        $('#mute').checked = p.audio.muted;
        $('#audio-note').textContent = p.audio.state === 'running' ? '' : `音: ${p.audio.state} ${p.audio.error || ''}`;
      } else $('#audio-note').textContent = 'この風景には音がありません';
    }
    const list = $('#surfaces');
    if (list.children.length !== s.surfaces.length) {
      list.textContent = '';
      for (const surface of s.surfaces) {
        const item = document.createElement('li');
        const link = document.createElement('a');
        link.href = surface.view_url;
        link.target = `_madoverse_${surface.id}`;
        link.textContent = `面 ${surface.id}`;
        item.appendChild(link);
        list.appendChild(item);
      }
    }
    $('#studio').textContent = s.studio && s.studio.available
      ? 'Studio: 接続中'
      : 'Studioが起動していません。取込とライブラリの整理は使えません（再生・切替・追跡は使えます）。';
    $('#connection').textContent = '接続中';
  }

  // Previous / next scene in the library's order (SPEC 14.2's phase-1 buttons).
  let lastScenes = [];
  async function step(delta) {
    const usable = lastScenes.filter((s) => !s.problem);
    if (usable.length < 2) return;
    const at = usable.findIndex((s) => s.active);
    const next = usable[((at < 0 ? 0 : at) + delta + usable.length) % usable.length];
    const body = { pack_id: next.pack_id };
    if (!next.builtin) body.version = Number(next.version);
    if (await send('/api/v1/scenes/activate', body)) message(`${next.title || next.pack_id} を準備しています`);
  }

  function renderScenes(data) {
    lastScenes = data.scenes;
    const list = $('#scenes');
    list.textContent = '';
    for (const scene of data.scenes) {
      const item = document.createElement('li');
      if (scene.active) item.className = 'active';
      const name = document.createElement('strong');
      name.textContent = scene.title || scene.pack_id;
      const badge = document.createElement('span');
      const depth = depthLabel(scene);
      badge.className = depth.depth ? 'badge depth' : 'badge';
      badge.textContent = scene.problem ? '読めません' : depth.text;
      const button = document.createElement('button');
      button.type = 'button';
      button.textContent = '表示';
      button.disabled = Boolean(scene.problem) || scene.active;
      button.addEventListener('click', async () => {
        const body = { pack_id: scene.pack_id };
        if (!scene.builtin) body.version = Number(scene.version);
        if (await send('/api/v1/scenes/activate', body)) message(`${name.textContent} を準備しています`);
      });
      const label = document.createElement('span');
      label.appendChild(name);
      label.appendChild(document.createTextNode(' '));
      label.appendChild(badge);
      item.appendChild(label);
      item.appendChild(button);
      list.appendChild(item);
    }
    $('#library-note').textContent = `ライブラリ: ${data.library_dir}`;
  }

  async function refresh() {
    try {
      const response = await fetch('/api/v1/status', { cache: 'no-store' });
      renderStatus(await response.json());
    } catch (_) {
      $('#connection').textContent = '接続待ち';
    }
  }
  async function refreshScenes() {
    try {
      const response = await fetch('/api/v1/scenes', { cache: 'no-store' });
      renderScenes(await response.json());
    } catch (_) { /* the next refresh tries again */ }
  }

  $('#prev-scene').addEventListener('click', () => step(-1));
  $('#next-scene').addEventListener('click', () => step(1));
  $('#play').addEventListener('click', () => playback({ action: status && status.playback && status.playback.playing ? 'pause' : 'play' }).then(refresh));
  $('#loop').addEventListener('change', (e) => playback({ loop: e.target.checked ? '1' : '0' }));
  $('#seek').addEventListener('input', () => { seeking = true; });
  $('#seek').addEventListener('change', async (e) => {
    if (status && status.playback) {
      const total = seconds(status.playback.duration_ns);
      await playback({ seek_ms: String(Math.min(total * 1000 - 1, (Number(e.target.value) / 1000) * total * 1000)) });
    }
    seeking = false;
  });
  $('#volume').addEventListener('change', (e) => playback({ volume_db: e.target.value }));
  $('#volume').addEventListener('input', (e) => { $('#volume-db').textContent = `${e.target.value} dB`; });
  $('#mute').addEventListener('change', (e) => playback({ mute: e.target.checked ? '1' : '0' }));
  $('#tracking').addEventListener('change', (e) => send('/api/v1/tracking', { enabled: e.target.checked }).then(refresh));
  $('#eye-z-mode').addEventListener('change', (e) => send('/api/v1/viewpoint', { eye_z_mode: e.target.value }).then(refresh));
  // SPEC 10.5: horizontal gain only; the vertical and depth gains stay as set.
  $('#gain-x').addEventListener('change', (e) => {
    const g = status && status.viewpoint && Array.isArray(status.viewpoint.gain) ? status.viewpoint.gain : [1, 1, 1];
    return send('/api/v1/viewpoint', { gain: [Number(e.target.value), g[1], g[2]] }).then(refresh);
  });

  refresh();
  refreshScenes();
  setInterval(refresh, 500);
  setInterval(refreshScenes, 5000);
})();

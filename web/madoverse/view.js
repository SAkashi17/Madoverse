'use strict';
// Madoverse surface page (SPEC 13.3): one fetch cycle at a time — the latest complete frame-set
// manifest, then this surface's image of exactly that set, checked against the manifest before
// drawing. Identifiers stay strings (they may exceed Number precision).
(() => {
  const surfaceId = decodeURIComponent(location.pathname.slice('/view/'.length));
  const canvas = document.querySelector('#image');
  const ctx = canvas.getContext('2d');
  const state = document.querySelector('#state');
  const notice = document.querySelector('#notice');
  const mouseLabel = document.querySelector('#mouse-label');
  const mouseBox = document.querySelector('#mouse');
  document.querySelector('#surface').textContent = surfaceId;

  // State-changing requests carry the session token of this page (SPEC 7.2).
  const tokenMeta = document.querySelector('meta[name="madoverse-token"]');
  const token = tokenMeta ? tokenMeta.content : '';
  const post = (url) => fetch(url, { method: 'POST', cache: 'no-store', headers: { 'X-Madoverse-Token': token } });
  const STALE_MS = 1500;
  let epoch = '';
  let after = '0';
  let layoutGeneration = 0;
  let sourceWidth = 0;
  let sourceHeight = 0;
  let lastNewSetAt = performance.now();
  let reportTimer = null;
  const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  const eyeMessages = {
    outside_eyebox: '観察範囲の外です。画面の正面へ戻ってください',
    unacquired: '顔の追跡を待っています',
    holding: '直前の視点を保持しています',
    waiting: '顔の追跡を待っています。直前の視点を保持しています',
  };

  function show(message) {
    notice.hidden = !message;
    notice.textContent = message || '';
  }

  function reportViewport(width, height, dpr) {
    clearTimeout(reportTimer);
    reportTimer = setTimeout(() => {
      post(`/api/v1/viewport/${encodeURIComponent(surfaceId)}?${new URLSearchParams({ width, height, dpr })}`).catch(() => {});
    }, 100);
  }

  // Letterboxed to keep the image's aspect ratio; any change discards decodes already started.
  function layout() {
    layoutGeneration += 1;
    if (!sourceWidth || !sourceHeight) return;
    const scale = Math.min(innerWidth / sourceWidth, innerHeight / sourceHeight);
    const width = sourceWidth * scale;
    const height = sourceHeight * scale;
    const left = (innerWidth - width) / 2;
    const top = (innerHeight - height) / 2;
    canvas.style.cssText = `left:${left}px;top:${top}px;width:${width}px;height:${height}px`;
    const dpr = devicePixelRatio || 1;
    canvas.width = Math.max(1, Math.round(width * dpr));
    canvas.height = Math.max(1, Math.round(height * dpr));
    reportViewport(width, height, dpr);
  }

  async function decode(blob) {
    if (typeof createImageBitmap === 'function') return createImageBitmap(blob);
    const url = URL.createObjectURL(blob);
    const image = new Image();
    try {
      image.src = url;
      await image.decode();
      return image;
    } finally {
      URL.revokeObjectURL(url);
    }
  }

  async function step() {
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), 3000);
    try {
      const query = new URLSearchParams({ after, epoch, wait_ms: '100' });
      const response = await fetch(`/api/v1/frame-sets/latest?${query}`, { cache: 'no-store', signal: controller.signal });
      const serverEpoch = response.headers.get('X-Server-Epoch') || '';
      if (response.status === 204) {
        if (serverEpoch && serverEpoch !== epoch) {
          epoch = serverEpoch;
          after = '0';
        }
        return 'idle';
      }
      if (!response.ok) throw new Error(`manifest ${response.status}`);
      const manifest = await response.json();
      epoch = manifest.server_epoch; // a restarted server: continue from its current set
      after = manifest.frame_set_id;
      lastNewSetAt = performance.now();
      const entry = manifest.surfaces.find((s) => s.id === surfaceId);
      if (!entry) {
        const excluded = manifest.excluded.find((e) => e.id === surfaceId);
        show(excluded ? `この面は表示されていません: ${excluded.reason}` : 'この面は現在の構成にありません');
        return 'excluded';
      }
      const generation = layoutGeneration;
      const startedEpoch = epoch;
      const image = await fetch(entry.url, { cache: 'no-store', signal: controller.signal });
      if (image.status === 410) return 'expired';
      if (!image.ok) throw new Error(`image ${image.status}`);
      const h = image.headers;
      if (h.get('X-Server-Epoch') !== manifest.server_epoch || h.get('X-Frame-Set-Id') !== manifest.frame_set_id ||
          h.get('X-Surface-Id') !== surfaceId || h.get('X-Surface-Set-Generation') !== manifest.surface_set_generation) {
        return 'mismatch'; // never draw an image of another set, surface or generation
      }
      const bitmap = await decode(await image.blob());
      if (generation !== layoutGeneration || startedEpoch !== epoch) {
        if (bitmap.close) bitmap.close();
        return 'stale';
      }
      if (entry.width !== sourceWidth || entry.height !== sourceHeight) {
        sourceWidth = entry.width;
        sourceHeight = entry.height;
        layout();
      }
      ctx.drawImage(bitmap, 0, 0, canvas.width, canvas.height);
      if (bitmap.close) bitmap.close();
      state.textContent = `組 ${manifest.frame_set_id}`;
      // Short notices only (SPEC 14.1): the eye first, then the Window's notice of the moment (a scene
      // that would not open, the camera, a finished import), then the material waiting for its pictures.
      const buffering = manifest.content && manifest.content.buffering;
      const notice = manifest.content && manifest.content.notice;
      show(eyeMessages[manifest.eye.state] || notice || (buffering ? '映像を読み込んでいます' : ''));
      return 'drawn';
    } finally {
      clearTimeout(timer);
    }
  }

  async function loop() {
    for (;;) {
      try {
        await step();
        if (performance.now() - lastNewSetAt > STALE_MS) show('表示の更新が止まっています');
      } catch (_) {
        state.textContent = '接続待ち';
        show('サーバーに接続できません。再接続しています');
        await pause(500);
      }
    }
  }

  let mouseBusy = false;
  canvas.addEventListener('pointermove', (event) => {
    if (!mouseBox.checked || mouseBusy) return;
    const rect = canvas.getBoundingClientRect();
    const u = (event.clientX - rect.left) / rect.width;
    const v = 1 - (event.clientY - rect.top) / rect.height;
    mouseBusy = true;
    post(`/api/v1/eye?${new URLSearchParams({ u, v })}`)
      .catch(() => {}).finally(() => { mouseBusy = false; });
  });
  fetch('/api/v1/status', { cache: 'no-store' }).then((r) => r.json()).then((status) => {
    mouseLabel.hidden = status.mode !== 'mouse';
  }).catch(() => {});

  document.querySelector('#start').addEventListener('click', () => {
    if (document.documentElement.requestFullscreen) document.documentElement.requestFullscreen().catch(() => {});
  });
  document.addEventListener('fullscreenchange', () => {
    document.body.classList.toggle('fullscreen', Boolean(document.fullscreenElement));
    layout();
  });
  addEventListener('resize', layout);
  loop();
})();

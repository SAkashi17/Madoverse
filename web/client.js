'use strict';
(() => {
  const surfaceId = decodeURIComponent(location.pathname.slice('/view/'.length));
  const canvas = document.querySelector('#image'), ctx = canvas.getContext('2d');
  const state = document.querySelector('#state'), calibration = document.querySelector('#calibration');
  document.querySelector('#surface').textContent = surfaceId;
  let generation = 0, running = false, controller = null, after = '0', epoch = '';
  let sourceWidth = 1, sourceHeight = 1, worker = null, mouseBusy = false;
  let reportController = null, reportTimer = null;
  let statusWorker = null, statusController = null;
  // Keep frame IDs and nanosecond metadata as strings (never Number).
  function layout(report = true) {
    const scale = Math.min(innerWidth / sourceWidth, innerHeight / sourceHeight);
    const width = sourceWidth * scale, height = sourceHeight * scale;
    const left = (innerWidth - width) / 2, top = (innerHeight - height) / 2;
    canvas.style.cssText = `left:${left}px;top:${top}px;width:${width}px;height:${height}px`;
    const dpr = devicePixelRatio || 1;
    canvas.width = Math.max(1, Math.round(width * dpr)); canvas.height = Math.max(1, Math.round(height * dpr));
    document.querySelector('#rectangle').textContent = JSON.stringify({surfaceId, css: {left, top, width, height},
      canvasPixels: {width: canvas.width, height: canvas.height}, streamPixels: {width: sourceWidth, height: sourceHeight}, dpr}, null, 2);
    if (report) {
      clearTimeout(reportTimer);
      reportTimer = setTimeout(async () => {
        if (reportController) reportController.abort();
        reportController = new AbortController();
        const timer = setTimeout(() => reportController?.abort(), 2000);
        try { await fetch(`/api/v1/viewport/${encodeURIComponent(surfaceId)}?${new URLSearchParams({width, height, dpr})}`,
          {method:'POST', signal:reportController.signal, cache:'no-store'}); } catch (_) { /* reconnect reports again */ }
        finally { clearTimeout(timer); reportController = null; }
      }, 100);
    }
  }
  async function decode(blob) {
    if ('createImageBitmap' in window) return await createImageBitmap(blob);
    const url = URL.createObjectURL(blob), image = new Image();
    try { image.src = url; await image.decode(); return image; }
    finally { URL.revokeObjectURL(url); }
  }
  function invalidate() {
    generation++; if (controller) controller.abort();
    epoch = ''; after = '0';
  }
  const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
  const tracking = document.querySelector('#tracking');
  const trackingReset = document.querySelector('#tracking-reset');
  let resettingTracking = false;
  function showStatus(status) {
    calibration.textContent = status.calibration_status === 'calibrated' && !status.viewport_requires_calibration
      ? '校正済み（表示領域を変更した場合は再確認）' : 'サンプル配置／未校正・近似追跡';
    tracking.textContent = '';
    trackingReset.hidden = status.mode !== 'camera';
    if (status.mode !== 'camera') return;
    const messages = {
      unacquired:'顔の追跡待ちです。顔全体をカメラに向けてください',
      tracking:'顔に追従しています',
      holding:'顔の推定が途切れたため、直前の視点を保持しています',
      waiting:'顔の推定を待っています。直前の視点を保持しています',
      recovering:'顔を再確認しています。視点の復帰を待ってください'
    };
    const observation = status.camera?.last_observation;
    const reason = observation?.accepted === false ? observation.rejection_reason : '';
    const advice = {
      reprojection_error:'顔の点とモデルのずれが大きいため、顔全体を正面から向けてください',
      no_face:'顔全体がカメラに入る位置へ戻ってください',
      target_mismatch:'直前に追跡できた位置へ戻ってください',
      head_orientation:'カメラへ顔を向けてください',
      ambiguous_candidates:'複数の顔候補があります。カメラに映る人を1人にしてください'
    };
    tracking.textContent = messages[status.tracking_state] || '顔の追跡状態を確認しています';
    if (status.tracking_state !== 'tracking' && advice[reason]) tracking.textContent += ` · ${advice[reason]}`;
  }
  trackingReset.addEventListener('click', async () => {
    if (resettingTracking) return;
    resettingTracking = true; trackingReset.disabled = true;
    const abort = new AbortController(), timer = setTimeout(() => abort.abort(), 2000);
    try {
      const response = await fetch('/api/v1/tracking/reset', {method:'POST', signal:abort.signal, cache:'no-store'});
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      tracking.textContent = '追跡のやり直しを受け付けました。顔全体をカメラへ向けてください';
    } catch (_) { tracking.textContent = '追跡をやり直せませんでした。接続を確認してもう一度押してください'; }
    finally { clearTimeout(timer); resettingTracking = false; trackingReset.disabled = false; }
  });
  async function statusLoop() {
    while (running) {
      const abort = new AbortController(); statusController = abort;
      const timer = setTimeout(() => abort.abort(), 2000);
      try {
        const response = await fetch('/api/v1/status', {cache:'no-store', signal:abort.signal});
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        const status = await response.json();
        if (running && !abort.signal.aborted) showStatus(status);
      } catch (_) { if (running) tracking.textContent = '追跡状態を取得できません。配信元との接続を確認してください'; }
      finally { clearTimeout(timer); statusController = null; }
      if (running) await pause(1000);
    }
  }
  async function loop() {
    while (running) {
      const ownGeneration = generation;
      controller = new AbortController();
      const timer = setTimeout(() => controller?.abort(), 2000);
      let bitmap = null;
      try {
        const query = new URLSearchParams({after, epoch, wait_ms:'100'});
        const response = await fetch(`/api/v1/frame/${encodeURIComponent(surfaceId)}?${query}`, {cache:'no-store', signal:controller.signal});
        if (!running || ownGeneration !== generation) continue;
        const nextEpoch = response.headers.get('X-Frame-Epoch');
        if (nextEpoch) epoch = nextEpoch;
        if (response.status === 204) { await pause(10); continue; }
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        const nextAfter = response.headers.get('X-Frame-Id');
        const renderStartedNs = response.headers.get('X-Render-Started-Ns') || '?';
        const eyeSequence = response.headers.get('X-Eye-Sequence') || '?';
        const receiveTime = performance.now();
        bitmap = await decode(await response.blob());
        // Resizes/reconnects invalidate even a delayed decode from an old request.
        if (!running || ownGeneration !== generation) continue;
        if (sourceWidth !== bitmap.width || sourceHeight !== bitmap.height) {
          sourceWidth = bitmap.width; sourceHeight = bitmap.height; layout();
        }
        ctx.drawImage(bitmap, 0, 0, canvas.width, canvas.height);
        after = nextAfter || '0';
        state.textContent = `接続中 · frame ${after}\nrender ns ${renderStartedNs} · eye ${eyeSequence}\n受信後デコード ${(performance.now()-receiveTime).toFixed(1)} ms`;
      } catch (error) {
        if (ownGeneration === generation && running) {
          state.textContent = `再接続中: ${error.message}`;
          invalidate(); await pause(250);
        }
      } finally {
        clearTimeout(timer); if (bitmap && bitmap.close) bitmap.close(); controller = null;
      }
    }
  }
  document.querySelector('#start').addEventListener('click', async () => {
    try { if (!document.fullscreenElement) await document.documentElement.requestFullscreen(); }
    catch (_) { state.textContent = '全画面を開始できません。ブラウザの設定を確認してください'; }
    invalidate(); running = true;
    // One loop owns request, receive, decode, and draw. A rapid restart waits for
    // an aborted old loop to exit before creating another loop.
    if (!worker) worker = loop().finally(() => { worker = null; });
    if (!statusWorker) statusWorker = statusLoop().finally(() => { statusWorker = null; });
    layout();
  });
  document.querySelector('#stop').addEventListener('click', () => { running = false; invalidate(); statusController?.abort(); state.textContent = '停止'; tracking.textContent = ''; });
  document.querySelector('#timing').addEventListener('change', event => { state.classList.toggle('timing', event.target.checked); });
  addEventListener('resize', () => { invalidate(); layout(); calibration.textContent = '表示領域が変更されました。実寸の再確認・再校正が必要です'; });
  addEventListener('pagehide', () => { running = false; invalidate(); statusController?.abort(); clearTimeout(reportTimer); reportController?.abort(); });
  canvas.addEventListener('pointermove', async event => {
    if (!document.querySelector('#mouse').checked || mouseBusy) return;
    const rect = canvas.getBoundingClientRect();
    const x = 2 * (event.clientX-rect.left)/rect.width - 1, y = 1 - 2 * (event.clientY-rect.top)/rect.height;
    mouseBusy = true; const abort = new AbortController(), timer = setTimeout(() => abort.abort(), 1000);
    try { await fetch(`/api/v1/eye?${new URLSearchParams({x, y})}`, {method:'POST', signal:abort.signal, cache:'no-store'}); }
    catch (_) {} finally { clearTimeout(timer); mouseBusy = false; }
  });
  layout(false);
})();

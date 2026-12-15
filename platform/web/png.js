// Invoke the selected API synchronously on trusted release. SDL's queued
// simulation edge cannot guarantee transient browser activation.
Module.installPNG = function(canvas, signal) {
  const bridge = Module.png = {controls: [], file: null, result: 0};
  let down, blockUntil = 0;
  bridge.clear = () => { down = null; bridge.controls = []; };
  bridge.routes = file => {
    if (!file || !isSecureContext) return 0;
    let flags = window.showSaveFilePicker && window.top === window ? 2 : 0;
    try {
      const policy = document.permissionsPolicy || document.featurePolicy;
      if ((!policy || policy.allowsFeature("web-share")) && navigator.share &&
          navigator.canShare?.({files:[file]})) flags |= 1;
    } catch {}
    return flags;
  };
  function hit(event) {
    if (event.target !== canvas || !event.isPrimary || event.button !== 0) return;
    const rect = canvas.getBoundingClientRect();
    const x = (event.clientX - rect.left) / rect.width;
    const y = (event.clientY - rect.top) / rect.height;
    return bridge.controls.find(c => x >= c.x && x < c.x+c.w && y >= c.y && y < c.y+c.h);
  }
  async function send(route, file) {
    if (!(bridge.routes(file) & route)) return 4; // Unsupported
    if (route === 1) {
      await navigator.share({files:[file]});
      return 6; // HandedOff
    }
    const handle = await window.showSaveFilePicker({
      suggestedName: "Image.png", types:[{description:"PNG",accept:{"image/png":[".png"]}}]
    });
    const output = await handle.createWritable();
    try { await output.write(file); await output.close(); }
    catch (e) { try { await output.abort(); } catch {} throw e; }
    const saved = await handle.getFile();
    if (saved.size !== file.size) return 5;
    const a = new Uint8Array(await saved.arrayBuffer());
    const b = new Uint8Array(await file.arrayBuffer());
    return a.every((v,i) => v === b[i]) ? 7 : 5;
  }
  function consume(e) { e.stopImmediatePropagation(); if (e.cancelable) e.preventDefault(); }
  function blocked() { return bridge.result || performance.now() < blockUntil; }
  const opts = {capture:true, passive:false, signal};
  window.addEventListener("pointerdown", e => {
    if (e.target !== canvas) return;
    if (blocked() || down) { consume(e); return; }
    const c = hit(e);
    if (!c || !e.isTrusted || !document.hasFocus()) return;
    down = {id:e.pointerId, control:c, file:bridge.file};
    consume(e);
    try { canvas.setPointerCapture(e.pointerId); } catch {}
  }, opts);
  window.addEventListener("pointerup", e => {
    if (!down || e.pointerId !== down.id) {
      if (blocked() && e.target === canvas) consume(e);
      return;
    }
    consume(e);
    const start = down;
    down = null;
    blockUntil = performance.now() + 350;
    const c = hit(e);
    if (!c || !e.isTrusted || !document.hasFocus() || document.hidden ||
        start.file !== bridge.file || JSON.stringify(start.control) !== JSON.stringify(c)) return;
    bridge.clear();
    bridge.result = 2; // Busy
    send(c.route, start.file).then(result => bridge.result = result,
      e => bridge.result = e.name === 'AbortError' ? 3 : 5).finally(() => {
        blockUntil = performance.now() + 350;
      });
  }, opts);
  window.addEventListener("pointercancel", e => {
    if (down?.id === e.pointerId) { bridge.clear(); blockUntil = performance.now() + 350; }
  }, opts);
  for (const type of ["mousedown","mouseup","click","touchstart","touchend","touchmove"]) {
    window.addEventListener(type, e => {
      if (e.target === canvas && (down || blocked())) consume(e);
    }, opts);
  }
};

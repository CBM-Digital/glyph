// Install after glyph_start succeeds. Embedders can retain their own lifecycle
// handlers by omitting this call.
Module['installLifecycle'] = function () {
  Module['removeLifecycle']?.();
  const controller = new AbortController();
  const {signal} = controller;
  Module['removeLifecycle'] = () => controller.abort();
  const canvas = Module['canvas'];
  Module.installPNG(canvas, signal);
  let suspended = false;
  function unlock() {
    const audio = Module['SDL2']?.audioContext;
    if (audio && audio.state !== 'running') audio.resume().catch(() => {});
  }
  function suspend() {
    if (suspended) return;
    suspended = true;
    Module.png.clear();
    Module['_glyph_background'](1);
  }
  function resume() {
    if (!suspended || document.hidden || !document.hasFocus()) return;
    suspended = false;
    canvas.focus();
    Module['_glyph_background'](0);
    unlock();
  }
  window.addEventListener('blur', suspend, {signal});
  window.addEventListener('focus', resume, {signal});
  document.addEventListener('visibilitychange', () => document.hidden ? suspend() : resume(), {signal});
  // SDL translates cancellation to a release. Discard the gesture and
  // deliver the same interruption as losing focus before SDL can commit it.
  window.addEventListener('touchcancel', event => {
    if (event.target !== canvas) return;
    event.stopImmediatePropagation();
    if (suspended) return;
    suspend();
    resume();
  }, {capture: true, signal});
  for (const type of ['pointerdown', 'pointerup', 'touchend', 'keydown']) {
    window.addEventListener(type, unlock, {capture: true, passive: true, signal});
  }
  canvas.focus();
  if (document.hidden || !document.hasFocus()) suspend();
};

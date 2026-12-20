// Keep outstanding promises from vibrating the phone after a stop or a newer pulse.
Module.haptic = (() => {
  let active;
  return (strength, duration) => {
    const previous = active;
    active = null;
    try {
      if (previous?.motor) previous.motor.reset()?.catch(() => {});
      else if (previous?.phone) navigator.vibrate(0);
    } catch {} // The controller may already have disconnected.
    if (!duration) return;

    const pulse = active = {};
    function vibrate() {
      if (active !== pulse) return;
      pulse.motor = null;
      try { pulse.phone = navigator.vibrate?.(duration); } catch {}
    }
    try {
      for (const pad of navigator.getGamepads?.() || []) {
        const motor = pad?.vibrationActuator;
        if (!motor?.playEffect) continue;
        pulse.motor = motor;
        motor.playEffect('dual-rumble', {
          duration, strongMagnitude: strength, weakMagnitude: strength
        }).catch(vibrate);
        return;
      }
    } catch {} // Gamepad access can be disabled by the embedding page.
    vibrate();
  };
})();

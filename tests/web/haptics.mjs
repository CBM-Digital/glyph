import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {runInNewContext} from 'node:vm';

const Module = {};
const navigator = {};
runInNewContext(readFileSync(new URL('../../platform/web/haptics.js', import.meta.url), 'utf8'),
                {Module, navigator});
Module.haptic(1, 25); // Unsupported browser.
const phone = [];
navigator.vibrate = duration => phone.push(duration);
Module.haptic(1, 50);
Module.haptic(0, 0);
assert.deepEqual(phone, [50, 0]);

let reject, resets = 0;
const motor = {
  playEffect(type, options) {
    assert.equal(type, 'dual-rumble');
    assert.equal(options.duration, 125);
    assert.equal(options.strongMagnitude, 0.75);
    assert.equal(options.weakMagnitude, 0.75);
    return new Promise((_, fail) => { reject = fail; });
  },
  reset() { resets++; return Promise.resolve(); }
};
navigator.getGamepads = () => [null, {vibrationActuator: motor}];
Module.haptic(0.75, 125);
Module.haptic(0, 0);
assert.equal(resets, 1);
reject();
await Promise.resolve();
assert.deepEqual(phone, [50, 0], 'late rejection after stop');
Module.haptic(0.75, 125);
reject();
await Promise.resolve();
assert.deepEqual(phone, [50, 0, 125], 'unsupported rumble falls back to vibration');

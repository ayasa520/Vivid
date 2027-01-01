import assert from 'node:assert/strict';
import test from 'node:test';

import {upscaleFields, upscaleLabel, upscalePreset, upscaleSchemes} from '../upscale.mjs';

test('all renderer presets are reachable and each editor field round-trips its ID', () => {
  const visited = new Set(upscaleSchemes.values());
  for (const id of visited) {
    const {scheme, fields} = upscalePreset(id);
    assert.equal(upscalePreset(id).id, id);
    const controls = upscaleFields(id);
    assert.deepEqual(controls.map(f => f.key), Object.keys(fields));
    for (const {key, value, choices} of controls) {
      assert.equal(choices.get(value), id);
      for (const [label, next] of choices) {
        assert.equal(upscalePreset(next).scheme, scheme);
        assert.equal(upscalePreset(next).fields[key], label);
        visited.add(next);
      }
    }
  }
  assert.deepEqual([...visited].sort((a, b) => a - b), Array.from({length: 33}, (_, i) => i));
  assert.equal(new Set(Array.from(visited, upscaleLabel)).size, visited.size);
});

test('legacy IDs resolve to official Anime4K modes and preserve the other selector', () => {
  assert.deepEqual([1, 2, 3, 4].map(upscaleLabel), [
    'Anime4K Mode C (Fast)', 'Anime4K Mode C (HQ)',
    'Anime4K Mode B (Fast)', 'Anime4K Mode A (Fast)',
  ]);
  const [mode, quality] = upscaleFields(11);
  assert.equal(mode.choices.get('Mode C+A'), 12);
  assert.equal(quality.choices.get('Fast'), 8);
  assert.equal(mode.choices.size, 6);
  assert.equal(quality.choices.size, 2);
});

test('only RCAS has stops and disabled processing has no fields', () => {
  assert.deepEqual(upscaleFields(0), []);
  assert.deepEqual(upscaleFields(16).map(f => f.key), ['filter']);
  assert.equal(upscaleFields(16)[0].choices.get('EASU + RCAS'), 17);
  assert.equal(upscaleFields(19)[0].choices.get('EASU'), 16);
  assert.equal(upscaleFields(19)[1].choices.get('0.5'), 18);
  assert.equal(upscaleLabel(21), 'NIS 20%');
});

test('CuNNy2 exposes all NVL models without changing the saved NIS IDs', () => {
  assert.equal(upscaleLabel(23), 'NIS 80%');
  const id = upscaleSchemes.get('CuNNy2');
  assert.equal(upscaleLabel(id), 'CuNNy2 3x12-NVL');
  const [field] = upscaleFields(id);
  assert.equal(field.key, 'model');
  assert.deepEqual([...field.choices.keys()], [
    'veryfast-NVL', 'faster-NVL', 'fast-NVL', '3x12-NVL', '4x12-NVL',
    '4x16-NVL', '4x24-NVL', '4x32-NVL', '8x32-NVL',
  ]);
});

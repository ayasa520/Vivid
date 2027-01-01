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
  assert.deepEqual([...visited].sort((a, b) => a - b), Array.from({length: 42}, (_, i) => i));
  assert.equal(new Set(Array.from(visited, upscaleLabel)).size, visited.size);
});

test('Anime4K modes use Fast/HQ pairs and preserve the other selector', () => {
  const names = ['Mode A', 'Mode B', 'Mode C', 'Mode A+A', 'Mode B+B', 'Mode C+A'];
  assert.equal(upscaleLabel(upscaleSchemes.get('Anime4K')), 'Anime4K Mode A (Fast)');
  for (const [quality, ids] of [['Fast', [1, 3, 5, 7, 9, 11]], ['HQ', [2, 4, 6, 8, 10, 12]]]) {
    for (const [index, id] of ids.entries()) {
      const [mode, tier] = upscaleFields(id);
      assert.equal(mode.value, names[index]);
      assert.equal(tier.value, quality);
      assert.deepEqual([...mode.choices.keys()], names);
      assert.deepEqual([...mode.choices.values()], ids);
      assert.deepEqual([...tier.choices.keys()], ['Fast', 'HQ']);
      for (const next of tier.choices.values())
        assert.equal(upscalePreset(next).fields.mode, mode.value);
    }
  }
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

test('CuNNy DS offers the nine luma models separately from NVL', () => {
  const id = upscaleSchemes.get('CuNNy DS');
  assert.equal(upscaleLabel(id), 'CuNNy 3x12-DS');
  const [field] = upscaleFields(id);
  assert.equal(field.key, 'model');
  assert.deepEqual([...field.choices.keys()], [
    'faster-DS', 'fast-DS', '2x12-DS', '3x12-DS', '4x12-DS',
    '4x16-DS', '4x24-DS', '4x32-DS', '8x32-DS',
  ]);
  assert.equal(upscaleLabel(32), 'CuNNy2 8x32-NVL');
  assert.equal(upscaleLabel(41), 'CuNNy 8x32-DS');
});

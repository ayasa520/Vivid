import assert from 'node:assert/strict';
import test from 'node:test';

import {
  createUpscaleEditor, upscaleFields, upscaleLabel, upscaleOptionLabel,
  upscalePreset, upscaleSchemes, upscaleStatusText, upscaleStrings,
} from '../upscale.mjs';

function translate(locale) {
  const catalog = upscaleStrings[locale];
  return (key, values = {}) => {
    if (key === 'inspector.inherit')
      return locale === 'en' ? 'Global' : '跟随全局';
    assert.ok(catalog[key], `Missing ${locale} text for ${key}`);
    return catalog[key].replace(/\{(\w+)\}/g, (_, name) => {
      assert.ok(Object.hasOwn(values, name), `Missing ${name} for ${key}`);
      return values[name];
    });
  };
}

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

test('following global hides details and selecting the same scheme copies every preset exactly', () => {
  const edit = createUpscaleEditor();
  const t = translate('zh-CN');
  for (let id = 0; id <= 41; id++) {
    const {scheme} = upscalePreset(id);
    const follow = edit(null, id, t);
    assert.equal(follow.scheme, '');
    assert.deepEqual(follow.options.get(''), {
      label: '跟随全局（' + (id ? scheme : '关闭') + '）', id: null,
    });
    assert.deepEqual(follow.fields, []);
    const override = edit(follow.options.get(scheme).id, id, t);
    assert.equal(override.scheme, scheme);
    assert.equal(override.id, id);
    assert.deepEqual(override.fields, upscaleFields(id));
  }
});

test('settings remember explicit presets independently and a new global value takes precedence on adoption', () => {
  const t = translate('en');
  const global = createUpscaleEditor();
  const local = createUpscaleEditor();
  assert.equal(global(4, null, t).options.has(''), false);
  local(10, 4, t);
  assert.equal(local(14, 4, t).options.get('Anime4K').id, 10);
  assert.equal(global(0, null, t).options.get('Anime4K').id, 4);
  assert.equal(local(null, 12, t).options.get('Anime4K').id, 12);
  assert.equal(local(12, 12, t).options.get('ArtCNN').id, 14);
  assert.equal(local(0, 12, t).scheme, 'Off');
  assert.equal(local(null, 0, t).scheme, '');
});

test('localized options keep the model names, filter names and RCAS values', () => {
  assert.deepEqual(Object.keys(upscaleStrings.en).sort(), Object.keys(upscaleStrings['zh-CN']).sort());
  for (const locale of Object.keys(upscaleStrings)) {
    const t = translate(locale);
    for (let id = 1; id <= 41; id++) {
      for (const {key, value} of upscaleFields(id))
        assert.ok(upscaleOptionLabel(key, value, t).includes(value));
    }
  }
  const t = translate('zh-CN');
  assert.equal(upscaleOptionLabel('mode', 'Mode C+A', t), 'Mode C+A（降噪放大后修复）');
  assert.equal(upscaleOptionLabel('scheme', 'CuNNy2', t), 'CuNNy2（NVL 插画）');
  assert.equal(upscaleOptionLabel('scheme', 'CuNNy DS', t), 'CuNNy DS（降噪锐化）');
  assert.equal(upscaleOptionLabel('model', 'C4F16 DS', t), 'C4F16 DS（降噪锐化）');
  assert.equal(upscaleOptionLabel('filter', 'EASU + RCAS', t), 'EASU + RCAS（放大并锐化）');
  assert.deepEqual(['1.0', '0.5', '0.2'].map(value => upscaleOptionLabel('stops', value, t)),
    ['弱（1.0 stops）', '中（0.5 stops）', '强（0.2 stops）']);
});

test('only active fixed-size models advertise 2× and mixed results retain counts and errors', () => {
  const t = translate('zh-CN');
  for (let mode = 1; mode <= 41; mode++) {
    const expected = (mode >= 13 && mode <= 15) || mode >= 24 ? '已按 2× 重建' : '生效中';
    assert.equal(upscaleStatusText({mode, upscaled: 1}, false, t), expected);
  }
  assert.equal(upscaleStatusText({mode: 1, restored: 1}, true, t), '原尺寸修复');
  assert.equal(upscaleStatusText({mode: 21, restored: 1}, true, t), '原尺寸处理');
  assert.equal(upscaleStatusText({mode: 25, skipped: 1}, false, t), '保留原画');
  assert.equal(upscaleStatusText({mode: 1, upscaled: 1, restored: 2, skipped: 3, error: -4}, true, t),
    [t('upscale.active'), t('upscale.mixed', {count: 2}), t('upscale.original', {count: 3}),
      t('upscale.failed', {code: -4})].join('\n'));
  assert.equal(upscaleStatusText({mode: 1, restored: 2, skipped: 1}, true, t),
    t('upscale.restored') + '\n' + t('upscale.original', {count: 1}));
  assert.equal(upscaleStatusText({mode: 30, reduced: true, error: -2}, true, t),
    t('upscale.reduced') + '\n' + t('upscale.memory'));
  assert.equal(upscaleStatusText({mode: 13}, true, t), t('upscale.noImages'));
  assert.equal(upscaleStatusText({mode: 24}, false, t), t('upscale.none'));
});

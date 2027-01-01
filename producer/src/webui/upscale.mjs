export const upscaleStrings = {
  en: {
    'option.detail': '{label} ({detail})',
    'upscale.field': '{setting} {field}',
    'upscale.title': 'Super resolution',
    'upscale.scheme': 'Scheme',
    'upscale.off': 'Off',
    'upscale.nvl': 'NVL illustrations',
    'upscale.ds': 'Denoise and sharpen',
    'upscale.mode': 'Mode',
    'upscale.mode.A': 'Restore lines',
    'upscale.mode.B': 'Gentle restoration',
    'upscale.mode.C': 'Denoise and upscale',
    'upscale.mode.A+A': 'Restore twice',
    'upscale.mode.B+B': 'Two gentle passes',
    'upscale.mode.C+A': 'Denoise, upscale, then restore',
    'upscale.quality': 'Quality',
    'upscale.primary': 'Main model {model}',
    'upscale.model': 'Model',
    'upscale.filter': 'Process',
    'upscale.easu': 'Upscale',
    'upscale.rcas': 'Upscale and sharpen',
    'upscale.stops': 'Sharpening',
    'upscale.stops.1.0': 'Light',
    'upscale.stops.0.5': 'Medium',
    'upscale.stops.0.2': 'Strong',
    'upscale.sharpness': 'Sharpness',
    'upscale.active': 'Active',
    'upscale.double': '2× reconstruction active',
    'upscale.native': 'Active at native size',
    'upscale.restored': 'Restored at native size',
    'upscale.skipped': 'Original pixels retained',
    'upscale.mixed': 'Other textures processed at native size ({count})',
    'upscale.original': 'Unprocessed textures ({count})',
    'upscale.none': 'No compatible video textures in this scene.',
    'upscale.noImages': 'No compatible image layers in this scene.',
    'upscale.reduced': 'Image enhancement is inactive while texture resolution is reduced. Select High Quality to enable it.',
    'upscale.memory': 'GPU memory allocation failed. Affected textures keep their original pixels.',
    'upscale.failed': 'Vulkan error {code}. Affected textures keep their original pixels.',
  },
  'zh-CN': {
    'option.detail': '{label}（{detail}）',
    'upscale.field': '{setting}的{field}',
    'upscale.title': '超分辨率',
    'upscale.scheme': '方案',
    'upscale.off': '关闭',
    'upscale.nvl': 'NVL 插画',
    'upscale.ds': '降噪锐化',
    'upscale.mode': '模式',
    'upscale.mode.A': '修复线条',
    'upscale.mode.B': '柔和修复',
    'upscale.mode.C': '降噪放大',
    'upscale.mode.A+A': '两次修复',
    'upscale.mode.B+B': '两次柔和修复',
    'upscale.mode.C+A': '降噪放大后修复',
    'upscale.quality': '档位',
    'upscale.primary': '主模型 {model}',
    'upscale.model': '模型',
    'upscale.filter': '处理',
    'upscale.easu': '放大',
    'upscale.rcas': '放大并锐化',
    'upscale.stops': '锐化',
    'upscale.stops.1.0': '弱',
    'upscale.stops.0.5': '中',
    'upscale.stops.0.2': '强',
    'upscale.sharpness': '锐度',
    'upscale.active': '生效中',
    'upscale.double': '已按 2× 重建',
    'upscale.native': '原尺寸处理',
    'upscale.restored': '原尺寸修复',
    'upscale.skipped': '保留原画',
    'upscale.mixed': '另有 {count} 个纹理按原尺寸处理。',
    'upscale.original': '另有 {count} 个纹理保留原画。',
    'upscale.none': '当前场景没有可处理的视频纹理。',
    'upscale.noImages': '当前场景没有可处理的图片图层。',
    'upscale.reduced': '当前纹理分辨率已降低，图片增强已停用。将纹理分辨率设为“高质量”即可启用。',
    'upscale.memory': '显存分配失败，受影响的纹理保留原画。',
    'upscale.failed': 'Vulkan 错误 {code}，受影响的纹理保留原画。',
  },
};

// Each mode uses consecutive Fast/HQ IDs matching Upscale::Mode in the renderer.
const anime = ['Mode A', 'Mode B', 'Mode C', 'Mode A+A', 'Mode B+B', 'Mode C+A'];

const presets = [
  [0, 'Off', {}],
  ...anime.flatMap((mode, index) => [
    [2 * index + 1, 'Anime4K', {mode, quality: 'Fast'}],
    [2 * index + 2, 'Anime4K', {mode, quality: 'HQ'}],
  ]),
  [13, 'ArtCNN', {model: 'C4F16'}],
  [14, 'ArtCNN', {model: 'C4F16 DS'}],
  [15, 'ArtCNN', {model: 'C4F32'}],
  [16, 'FSR 1', {filter: 'EASU'}],
  [17, 'FSR 1', {filter: 'EASU + RCAS', stops: '1.0'}],
  [18, 'FSR 1', {filter: 'EASU + RCAS', stops: '0.5'}],
  [19, 'FSR 1', {filter: 'EASU + RCAS', stops: '0.2'}],
  [20, 'NIS', {sharpness: '0%'}],
  [21, 'NIS', {sharpness: '20%'}],
  [22, 'NIS', {sharpness: '50%'}],
  [23, 'NIS', {sharpness: '80%'}],
  [24, 'CuNNy2', {model: 'veryfast-NVL'}],
  [25, 'CuNNy2', {model: 'faster-NVL'}],
  [26, 'CuNNy2', {model: 'fast-NVL'}],
  [27, 'CuNNy2', {model: '3x12-NVL'}],
  [28, 'CuNNy2', {model: '4x12-NVL'}],
  [29, 'CuNNy2', {model: '4x16-NVL'}],
  [30, 'CuNNy2', {model: '4x24-NVL'}],
  [31, 'CuNNy2', {model: '4x32-NVL'}],
  [32, 'CuNNy2', {model: '8x32-NVL'}],
  [33, 'CuNNy DS', {model: 'faster-DS'}],
  [34, 'CuNNy DS', {model: 'fast-DS'}],
  [35, 'CuNNy DS', {model: '2x12-DS'}],
  [36, 'CuNNy DS', {model: '3x12-DS'}],
  [37, 'CuNNy DS', {model: '4x12-DS'}],
  [38, 'CuNNy DS', {model: '4x16-DS'}],
  [39, 'CuNNy DS', {model: '4x24-DS'}],
  [40, 'CuNNy DS', {model: '4x32-DS'}],
  [41, 'CuNNy DS', {model: '8x32-DS'}],
].map(([id, scheme, fields]) => ({id, scheme, fields}));

const byId = new Map(presets.map(preset => [preset.id, preset]));
export const upscaleSchemes = new Map([
  ['Off', 0], ['Anime4K', 1], ['ArtCNN', 13], ['CuNNy2', 27], ['CuNNy DS', 36],
  ['FSR 1', 16], ['NIS', 21],
]);

export function upscalePreset(id) {
  return byId.get(id) ?? byId.get(0);
}

export function upscaleLabel(id) {
  const {scheme, fields} = upscalePreset(id);
  if (fields.mode)
    return `${scheme} ${fields.mode} (${fields.quality})`;
  if (fields.stops)
    return `${scheme} ${fields.filter} (${fields.stops} stops)`;
  if (scheme === 'CuNNy DS')
    return `CuNNy ${fields.model}`;
  return [scheme, ...Object.values(fields)].join(' ');
}

export function upscaleFields(id) {
  const {scheme, fields} = upscalePreset(id);
  const family = presets.filter(preset => preset.scheme === scheme);
  return Object.entries(fields).map(([key, value]) => {
    const choices = new Map();
    for (const preset of family) {
      const option = preset.fields[key];
      if (option === undefined)
        continue;
      // Keep other selections (e.g. HQ) when changing one field. Switching
      // from plain EASU to RCAS starts with the first available stop value.
      if (Object.entries(fields).every(([k, v]) => k === key ||
          preset.fields[k] === undefined || preset.fields[k] === v)) {
        if (!choices.has(option))
          choices.set(option, preset.id);
      }
    }
    return {key, value, choices};
  });
}

export function upscaleOptionLabel(key, value, t) {
  const describe = detail => t('option.detail', {label: value, detail});
  if (value === 'Off')
    return t('upscale.off');
  if (value === 'CuNNy2')
    return describe(t('upscale.nvl'));
  if (value === 'CuNNy DS' || value === 'C4F16 DS')
    return describe(t('upscale.ds'));
  if (key === 'mode')
    return describe(t('upscale.mode.' + value.slice('Mode '.length)));
  if (key === 'filter')
    return describe(t(value === 'EASU' ? 'upscale.easu' : 'upscale.rcas'));
  if (key === 'stops')
    return t('option.detail', {label: t('upscale.stops.' + value), detail: `${value} stops`});
  return value;
}

// Each row remembers only its own explicit selections. Choosing the inherited
// scheme directly copies the complete effective preset, even after the user
// has edited that scheme locally and returned to following the global value.
export function createUpscaleEditor() {
  const remembered = new Map();
  return (value, globalId, t) => {
    const inherit = globalId != null && value == null;
    const preset = upscalePreset(inherit ? globalId : value);
    if (!inherit)
      remembered.set(preset.scheme, preset.id);
    const options = new Map();
    if (globalId != null) {
      const {scheme} = upscalePreset(globalId);
      const detail = scheme === 'Off' ? t('upscale.off') : scheme;
      options.set('', {label: t('option.detail', {label: t('inspector.inherit'), detail}), id: null});
    }
    for (const [scheme, fallback] of upscaleSchemes) {
      const id = scheme === preset.scheme ? preset.id : remembered.get(scheme) ?? fallback;
      options.set(scheme, {label: upscaleOptionLabel('scheme', scheme, t), id});
    }
    return {
      options, id: preset.id, scheme: inherit ? '' : preset.scheme,
      fields: inherit ? [] : upscaleFields(preset.id),
    };
  };
}

export function upscaleStatusText(status, image, t) {
  const {mode, upscaled, restored, skipped, error} = status;
  const {scheme} = upscalePreset(mode);
  const messages = [];
  if (image && status.reduced)
    messages.push(t('upscale.reduced'));
  if (upscaled) {
    const fixed = scheme === 'ArtCNN' || scheme === 'CuNNy2' || scheme === 'CuNNy DS';
    messages.push(t(fixed ? 'upscale.double' : 'upscale.active'));
  }
  if (restored) {
    const native = scheme === 'Anime4K' ? 'upscale.restored' : 'upscale.native';
    messages.push(upscaled ? t('upscale.mixed', {count: restored}) : t(native));
  }
  if (skipped)
    messages.push(upscaled || restored ? t('upscale.original', {count: skipped}) : t('upscale.skipped'));
  if (error) {
    const VK_ERROR_OUT_OF_DEVICE_MEMORY = -2;
    messages.push(error === VK_ERROR_OUT_OF_DEVICE_MEMORY
      ? t('upscale.memory') : t('upscale.failed', {code: error}));
  }
  return messages.join('\n') || t(image ? 'upscale.noImages' : 'upscale.none');
}

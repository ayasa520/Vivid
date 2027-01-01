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

// An entire preset is one persisted integer per material. Keep option order
// independent of the IDs so existing wallpapers can retain their settings.
const anime = [
  ['Mode A', 4, 6],
  ['Mode B', 3, 5],
  ['Mode C', 1, 2],
  ['Mode A+A', 7, 10],
  ['Mode B+B', 8, 11],
  ['Mode C+A', 9, 12],
];

const presets = [
  [0, 'Off', {}],
  ...anime.flatMap(([mode, fast, hq]) => [
    [fast, 'Anime4K', {mode, quality: 'Fast'}],
    [hq, 'Anime4K', {mode, quality: 'HQ'}],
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
].map(([id, scheme, fields]) => ({id, scheme, fields}));

const byId = new Map(presets.map(preset => [preset.id, preset]));
export const upscaleSchemes = new Map([
  ['Off', 0], ['Anime4K', 1], ['ArtCNN', 13], ['CuNNy2', 27], ['FSR 1', 16], ['NIS', 21],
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

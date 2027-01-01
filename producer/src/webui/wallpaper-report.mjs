import {upscaleLabel} from './upscale.mjs';

export const reportEmail = 'ayasa0520@gmail.com';
const issueUrl = 'https://github.com/ayasa520/Vivid/issues/new';

export function workshopId(project) {
  // A loose file or a numeric local directory is not a Workshop item.
  const folder = project.path.match(/\/workshop\/content\/431960\/([1-9]\d{0,19})\/?$/i);
  if (folder)
    return folder[1];
  const id = project.workshopId;
  if (typeof id !== 'string' && !Number.isSafeInteger(id))
    return '';
  return /^[1-9]\d{0,19}$/.test(String(id)) ? String(id) : '';
}

function diagnosticText(value) {
  // Diagnostics may contain quoted paths, paths with spaces or URLs with
  // query parameters. Drop the rest of that line rather than guessing where
  // the private part ends. Keep the error category and any preceding codes.
  return String(value)
    .replace(/(?:\b[a-z][\w+.-]*:\/\/|[a-z]:\\|[\\/](?=\S)).*$/gim, '[path]')
    .replace(/\S+@\S+/g, '[email]')
    .replace(/\b[\da-f]{8}(?:-?[\da-f]{4}){3}-?[\da-f]{12}\b/gi, '[id]')
    .replace(/[<>\x60\x00-\x1f\x7f]/g, ' ')
    .replace(/\s+/g, ' ').trim();
}

function errorSummary(message, project) {
  // Remove the known paths first so "Failed to load <file>: <reason>"
  // retains the reason. A scene diagnostic can also start with a basename.
  let detail = message.replace(/^renderer route \d+: .*? · /, '');
  for (const path of [project.entryPath, project.path]) {
    if (path)
      detail = detail.replaceAll(path, '[wallpaper]');
  }
  const text = diagnosticText(detail);
  return text.length > 320 ? text.slice(0, 319) + '…' : text;
}

function displayInfo(output) {
  if (!output)
    return '';
  const {physicalWidth, physicalHeight, scale, refreshRateMhz, desktop} = output;
  return [
    desktop && diagnosticText(desktop),
    physicalWidth && physicalHeight && `${physicalWidth}x${physicalHeight}`,
    refreshRateMhz && `${refreshRateMhz / 1000} Hz`,
    scale && `${scale}x`,
  ].filter(Boolean).join(' · ');
}

export function wallpaperDiagnostics({project, environment, state, displayKey, errors}) {
  // Construct a small allowlist. The state also contains every library path,
  // display identifier, saved text property and application playback rule.
  const {global = {}, outputs = []} = state;
  const entry = global['per-output-projects']?.[displayKey];
  const saved = (entry?.['saved-projects'] ?? entry?.savedProjects)?.[project.path];
  const output = outputs.find(item => item.displayKey === displayKey);
  const id = workshopId(project);
  const ext = project.entryPath?.match(/\.(pkg|json|html?|mp4|m4v|mov|mkv|webm)$/i)?.[1];
  const lines = [];
  const add = (key, ...values) => {
    const text = values.filter(Boolean).join(' · ');
    if (text)
      lines.push(`- ${key}: ${text}`);
  };

  add('Wallpaper', project.type, ext?.toLowerCase(), !id && 'local');
  if (id)
    add('Workshop', `https://steamcommunity.com/sharedfiles/filedetails/?id=${id}`);
  for (const error of new Set(errors.map(message => errorSummary(message, project))))
    add('Error', error);
  const {version, package: build, os, kernel, arch, desktop, session} = environment;
  add('Vivid', ...[version, build].filter(Boolean).map(diagnosticText));
  add('System', ...[os, kernel, arch, desktop, session].filter(Boolean).map(diagnosticText));
  const gpu = state['resolved-device-name'];
  add('GPU', gpu ? diagnosticText(gpu) : state['gpu-devices']?.length === 0 && 'unavailable');
  add('Display', global['multi-display-mode'], `${outputs.length} output${outputs.length === 1 ? '' : 's'}`,
    displayInfo(output));

  const fit = saved?.['content-fit'] ?? entry?.['content-fit'] ?? global['content-fit'];
  const mute = entry?.mute || (saved?.mute ?? global.mute);
  const volume = saved?.volume ?? global.volume;
  add('Playback', ['', 'cover', 'fill', 'stretch'][fit],
    typeof mute === 'boolean' && (mute ? 'muted' : 'unmuted'),
    Number.isInteger(volume) && `volume=${volume}%`);
  if (project.type === 'scene') {
    const assets = state['scene-assets-error'] ? 'unavailable'
      : global['scene-assets-directory'] ? 'custom'
      : state['resolved-scene-assets-directory'] ? 'auto' : 'none';
    add('Scene', global['scene-fps'] && `${global['scene-fps']} FPS`,
      global['scene-shader-source'] && `shaders=${global['scene-shader-source']}`, `assets=${assets}`);
    const graphics = ['reflections', 'volumetrics', 'shadows', 'postprocessing', 'antialiasing', 'texture-resolution'];
    add('Graphics', graphics.filter(key => global['gfx-' + key] != null)
      .map(key => `${key}=${global['gfx-' + key]}`).join(', '));
  }
  const upscale = state['renderer-upscaling']?.[displayKey];
  for (const key of ['scene-image-upscale', 'scene-video-upscale', 'video-upscale']) {
    const mode = saved?.[key] ?? global[key];
    if (!key.startsWith(project.type + '-') || !Number.isInteger(mode))
      continue;
    const kind = key.includes('image') ? 'image' : 'video';
    const status = upscale?.projectPath === project.path && upscale[kind];
    add(key, `mode=${mode}`, upscaleLabel(mode),
      status?.mode === mode && status.error && `error=${status.error}`);
  }
  return lines.join('\n');
}

export function reportDraft(subject, description, diagnostics) {
  const title = subject.replace(/[\r\n]+/g, ' ').trim();
  const body = [description.trim(), diagnostics.trim()].filter(Boolean).join('\n\n');
  // A lone surrogate can occur when a text field clips a pasted emoji.
  const encode = value => encodeURIComponent(value.replace(/[\ud800-\udfff]/gu, '\ufffd'));
  const github = `${issueUrl}?title=${encode(title)}`;
  const mail = `mailto:${reportEmail}?subject=${encode(title)}`;
  const link = (base, text, limit) => {
    const href = `${base}&body=${encode(text)}`;
    return href.length <= limit ? href : base;
  };
  return {
    body,
    github: link(github, body, 7800),
    mail: link(mail, body.replace(/\r?\n/g, '\r\n'), 2000),
  };
}

import assert from 'node:assert/strict';
import test from 'node:test';

import {reportDraft, wallpaperDiagnostics, workshopId} from '../wallpaper-report.mjs';

test('only use a numeric Workshop ID or the Wallpaper Engine Workshop layout', () => {
  assert.equal(workshopId({path: '/library/123', workshopId: 4321}), '4321');
  assert.equal(workshopId({path: '/Steam/Workshop/Content/431960/123'}), '123');
  for (const workshopIdValue of [null, -1, 0, '42&body=bad', 'abc', ['123'], 2 ** 54]) {
    assert.equal(workshopId({path: '/home/me/123', workshopId: workshopIdValue}), '');
  }
  assert.equal(workshopId({path: '/Steam/workshop/content/100/123'}), '');
});

test('scope a scene report to one display and keep the failure reason without private paths', () => {
  const project = {path: '/home/user/My scene', entryPath: '/home/user/My scene/scene.pkg',
    type: 'scene', workshopId: '123'};
  const state = {
    global: {
      'scene-shader-source': 'builtin', 'scene-assets-directory': '/private/assets',
      'scene-fps': 60, 'gfx-reflections': false, 'scene-image-upscale': 2, 'scene-video-upscale': 3,
      'application-rules': [{name: 'private app'}],
      'per-output-projects': {
        monitor: {'saved-projects': {
          [project.path]: {'scene-image-upscale': 0, 'user-properties': {name: 'private text'}},
          '/other': {'scene-image-upscale': 4},
        }},
      },
    },
    'resolved-device-name': 'NVIDIA Max-Q / Mobile', 'resolved-device-uuid': 'private GPU ID',
    outputs: [
      {displayKey: 'other', physicalWidth: 3840, physicalHeight: 2160},
      {displayKey: 'monitor', displayName: 'private screen', physicalWidth: 1920,
        physicalHeight: 1080, scale: 1.5, refreshRateMhz: 59940},
    ],
    'renderer-upscaling': {monitor: {projectPath: '/other', video: {mode: 3, error: -2}}},
  };
  const diagnostics = wallpaperDiagnostics({
    project, state, environment: {version: '2.0', package: 'Flatpak'}, displayKey: 'monitor',
    errors: [
      "renderer route 1 failed to start: Failed to load scene '/home/user/My scene/scene.pkg': cannot open scene package",
      'renderer route 1: My scene · missing file: /private/dir with spaces/file.png',
      'load https://private.example/image?key=private',
    ],
  });
  assert.match(diagnostics, /steamcommunity\.com\/sharedfiles\/filedetails\/\?id=123/);
  assert.match(diagnostics, /cannot open scene package/);
  assert.match(diagnostics, /missing file/);
  assert.match(diagnostics, /Vivid: 2\.0 · Flatpak/);
  assert.match(diagnostics, /1920x1080 · 59\.94 Hz · 1\.5x/);
  assert.match(diagnostics, /Max-Q \/ Mobile/);
  assert.match(diagnostics, /reflections=false/);
  assert.match(diagnostics, /scene-image-upscale: mode=0/);
  assert.match(diagnostics, /scene-video-upscale: mode=3/);
  assert.match(diagnostics, /Anime4K Mode B \(Fast\)/);
  assert.doesNotMatch(diagnostics, /private|monitor|home|My scene|3840|error=-2|with spaces/);
});

test('a local video report omits filenames and unrelated configuration', () => {
  const path = '/home/user/Family video.mp4';
  const result = wallpaperDiagnostics({
    project: {path, entryPath: path, title: 'Family video', type: 'video'},
    state: {global: {'scene-fps': 60, 'video-upscale': 1}}, environment: {}, displayKey: '',
    errors: ['Failed to play /home/user/Family video.mp4', 'device user@example.com failed'],
  });
  assert.match(result, /video · mp4 · local/);
  assert.match(result, /video-upscale: mode=1/);
  assert.doesNotMatch(result, /Family|user|@|Workshop|Scene/);
});

test('playback diagnostics describe the chosen wallpaper and respect display mute', () => {
  const project = {path: '/lake', type: 'video'};
  const entry = {'content-fit': 2, 'saved-projects': {
    '/lake': {'content-fit': 3, mute: false, volume: 0, 'user-properties': {volume: 90}},
  }};
  const state = {global: {'content-fit': 1, mute: true, volume: 60, 'per-output-projects': {panel: entry}}};
  const report = () => wallpaperDiagnostics({project, state, environment: {}, displayKey: 'panel', errors: []});
  assert.match(report(), /Playback: stretch · unmuted · volume=0%/);
  entry.mute = true;
  assert.match(report(), /Playback: stretch · muted · volume=0%/);
  project.path = '/other';
  assert.match(report(), /Playback: fill · muted · volume=60%/);
});

test('drafts preserve edited text and never interpret it as extra query parameters', () => {
  const title = 'Video + 音频 &labels=bug #123';
  const description = '黑屏 🖥️\nA+B & ? = % #';
  const draft = reportDraft(title, description, '- GPU: test');
  const github = new URL(draft.github);
  const mail = new URL(draft.mail);
  assert.equal(github.origin + github.pathname, 'https://github.com/ayasa520/Vivid/issues/new');
  assert.equal(mail.protocol + mail.pathname, 'mailto:ayasa0520@gmail.com');
  assert.deepEqual([...github.searchParams], [['title', title], ['body', draft.body]]);
  assert.deepEqual([...mail.searchParams], [['subject', title], ['body', draft.body.replaceAll('\n', '\r\n')]]);
  assert.equal(draft.body, description + '\n\n- GPU: test');
  assert.doesNotMatch(draft.mail, /\+/);
});

test('long drafts keep the full text for copying and omit oversized URL parameters', () => {
  const medium = reportDraft('Issue', '黑'.repeat(250), 'diagnostics');
  assert.equal(new URL(medium.mail).searchParams.has('body'), false);
  assert.equal(new URL(medium.github).searchParams.get('body'), medium.body);
  const long = reportDraft('Issue', '黑'.repeat(1000), 'diagnostics');
  assert.equal(long.body, '黑'.repeat(1000) + '\n\ndiagnostics');
  assert.deepEqual([...new URL(long.github).searchParams], [['title', 'Issue']]);
  assert.deepEqual([...new URL(long.mail).searchParams], [['subject', 'Issue']]);
});

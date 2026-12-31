import assert from 'node:assert/strict';
import test from 'node:test';

import {wallpaperSources} from '../wallpaper-library.mjs';

const path = '/games';
const steam = {type: 'steam', path};
const legacy = {global: {'change-wallpaper-directory-path': path}};

test('a single-library response can show Steam wallpapers without a sources field', () => {
  const roots = [path + '/steamapps/workshop/content/431960'];
  const response = {libraryPath: path, roots, projects: [{path: roots[0] + '/123'}]};
  assert.deepEqual(wallpaperSources(response, legacy), [steam]);
  assert.deepEqual(wallpaperSources({}, {
    ...legacy, 'resolved-scene-assets-directory': path + '/steamapps/common/wallpaper_engine/assets',
  }), [steam]);
});

test('refreshing legacy settings with custom assets keeps the type found during the scan', () => {
  const state = {...legacy, 'resolved-scene-assets-directory': '/custom/assets'};
  const scanned = wallpaperSources({libraryPath: path, roots: [path + '/steamapps/workshop/content/431960']}, state);
  assert.deepEqual(wallpaperSources({}, state, scanned), [steam]);
  assert.deepEqual(wallpaperSources({sources: []}, state, scanned), []);
  assert.deepEqual(wallpaperSources({libraryPath: '/local', roots: ['/local']}, state, scanned),
    [{type: 'folder', path: '/local'}]);
});

test('legacy local folders and video files stay in their respective groups', () => {
  for (const [libraryPath, type] of [['/local', 'folder'], ['/local/海 风.MP4', 'video']]) {
    assert.deepEqual(wallpaperSources({libraryPath, roots: [libraryPath]}, {}),
      [{type, path: libraryPath}]);
  }
});

test('a missing list preserves configured sources while an explicit clear wins', () => {
  const sources = [steam, {type: 'folder', path: '/local'}, {type: 'video', path: '/item.mov'}];
  const state = {global: {...legacy.global, 'wallpaper-sources': sources}};
  assert.deepEqual(wallpaperSources({libraryPath: path}, state), sources);
  assert.deepEqual(wallpaperSources({sources: []}, state), []);
  assert.deepEqual(wallpaperSources({}, {global: {...legacy.global, 'wallpaper-sources': []}}), []);
  assert.deepEqual(wallpaperSources({sources: [steam]}, legacy), [steam]);
});

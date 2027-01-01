import assert from 'node:assert/strict';
import test from 'node:test';

import {librarySnapshot, sourceLabel} from '../wallpaper-library.mjs';

const empty = {sources: [], unavailable: new Set()};
const steam = {type: 'steam', path: '/games'};
const folder = {type: 'folder', path: '/games'};
const video = {type: 'video', path: '~/Videos/海 风.MP4'};
const t = (key, {folder} = {}) => key === 'library.videoFolder' ? `Local video · ${folder}` : key;

test('the library keeps the configured order and distinguishes source types at the same path', () => {
  const sources = [video, folder, steam];
  const list = librarySnapshot(empty, {sources, unavailable: [1]});
  assert.deepEqual(list.sources, sources);
  assert.deepEqual(list.unavailable, new Set([1]));
  assert.deepEqual(sourceLabel(list.sources[1], t), {title: 'library.folder', detail: '/games'});
  assert.deepEqual(sourceLabel(list.sources[2], t), {title: 'library.steam', detail: '/games'});
});

test('video rows show the filename and directory without changing the source path', () => {
  assert.deepEqual(sourceLabel(video, t), {title: '海 风.MP4', detail: 'Local video · ~/Videos'});
  assert.equal(video.path, '~/Videos/海 风.MP4');
  assert.deepEqual(sourceLabel({type: 'video', path: '/<test>  1.webm'}, t),
    {title: '<test>  1.webm', detail: 'Local video · /'});
  assert.deepEqual(sourceLabel({type: 'video', path: 'unavailable.mp4'}, t),
    {title: 'library.video', detail: 'unavailable.mp4'});
});

test('settings refreshes and identical scans keep the current availability and controls', () => {
  const sources = [steam, video];
  const offline = librarySnapshot(empty, {sources, unavailable: [1]});
  assert.equal(librarySnapshot(offline, {sources: [{...steam}, {...video}]}), offline);
  assert.equal(librarySnapshot(offline, {sources, unavailable: [1]}), offline);
  const mounted = librarySnapshot(offline, {sources, unavailable: []});
  assert.deepEqual(mounted.unavailable, new Set());
});

test('removing or reordering sources never assigns an offline marker to a different path', () => {
  const offline = librarySnapshot(empty, {sources: [video, steam], unavailable: [0]});
  const reordered = librarySnapshot(offline, {sources: [steam, video], unavailable: [1]});
  assert.deepEqual(reordered.unavailable, new Set([1]));
  assert.deepEqual(librarySnapshot(offline, {sources: [steam]}).unavailable, new Set());
  assert.deepEqual(librarySnapshot(offline, {sources: []}), empty);
});

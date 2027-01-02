import assert from 'node:assert/strict';
import test from 'node:test';

import {applyProjectMetadata, changeMembership, matchingProjects, uniqueTags} from '../playlist-library.mjs';
import {editedPlaylists, playlistStrings} from '../smart-playlists.mjs';

const projects = [
  {configId: 'workshop:10', title: 'Clouds', tags: ['Nature', 'Dusk'], favorite: true},
  {configId: 'workshop:11', title: 'Autumn', tags: ['Nature', 'Sky']},
  {configId: 'workshop:12', title: 'Beach', contentrating: 'Mature', favorite: true},
  {configId: 'path:/clip', title: 'Desert', tags: []},
];
const titles = (rule, ratings) => matchingProjects(projects, rule, ratings).map(item => item.title);

test('changing favorites and personal tags always starts with the author tags', () => {
  const project = {configId: 'path:/clip', tags: ['Nature']};
  applyProjectMetadata(project, {'path:/clip': {favorite: true, tags: [' nature ', '雾']}});
  assert.deepEqual(project.tags, ['Nature', '雾']);
  assert.equal(project.favorite, true);
  applyProjectMetadata(project, {});
  assert.deepEqual(project.tags, ['Nature']);
  assert.equal(project.favorite, false);
  assert.deepEqual(uniqueTags([' Sky ', '', 'SKY', '   ', '云']), ['Sky', '云']);
});

test('adding and removing cards affects only the selected playlist in insertion order', () => {
  const initial = {'auto-fill': false, items: ['workshop:11']};
  let rule = changeMembership(initial, 'workshop:10', false);
  rule = changeMembership(rule, 'path:/clip', false);
  assert.deepEqual(titles(rule), ['Autumn', 'Clouds', 'Desert']);
  rule = changeMembership(rule, 'path:/clip', false, 'workshop:11');
  assert.deepEqual(titles(rule), ['Desert', 'Autumn', 'Clouds']);
  rule = changeMembership(rule, 'workshop:10', true);
  assert.deepEqual(titles(rule), ['Desert', 'Autumn']);
  assert.deepEqual(initial.items, ['workshop:11']);
  assert.deepEqual(titles({'auto-fill': false}), []);
});

test('automatic additions respect hidden ratings, favorites and any or all tags', () => {
  assert.deepEqual(titles({}), ['Autumn', 'Clouds', 'Desert']);
  assert.deepEqual(titles({'favorites-only': true}, {Mature: true}), ['Beach', 'Clouds']);
  assert.deepEqual(titles({'favorites-only': true, tags: ['Sky']}), []);
  assert.deepEqual(titles({tags: ['Unspecified']}), ['Desert']);
  assert.deepEqual(titles({tags: ['sky', 'DUSK']}), ['Autumn', 'Clouds']);
  assert.deepEqual(titles({'match-all-tags': true, tags: ['nature', 'dusk']}), ['Clouds']);
  assert.deepEqual(titles({items: ['workshop:12'], 'auto-fill': false}), []);
});

test('a removed automatic match stays out until explicitly added again', () => {
  let rule = {tags: ['nature'], items: ['path:/missing', 'path:/clip', 'workshop:10']};
  assert.deepEqual(titles(rule), ['Desert', 'Clouds', 'Autumn']);
  rule = changeMembership(rule, 'workshop:11', true);
  assert.deepEqual(titles(rule), ['Desert', 'Clouds']);
  rule = changeMembership(rule, 'workshop:11', false);
  assert.deepEqual(titles(rule), ['Desert', 'Clouds', 'Autumn']);
  assert.deepEqual(rule.excluded, []);
  assert.equal(rule.items[0], 'path:/missing');
});

test('both locales cover all playlist actions and labels', () => {
  assert.deepEqual(Object.keys(playlistStrings.en).sort(), Object.keys(playlistStrings['zh-CN']).sort());
});

test('a new conditional list takes precedence over a generic list and respects existing priorities', () => {
  const display = {name: 'Monitor', 'display-key': 'DP-1'};
  const fallback = {name: 'Default', appearance: 'any'};
  const night = {name: 'Night', start: '19:00', end: '06:00', appearance: 'dark'};
  const lists = [display, fallback];
  assert.deepEqual(editedPlaylists(lists, -1, night), {updated: [display, night, fallback], selected: 1});
  assert.deepEqual(editedPlaylists([fallback, display], 1, night), {updated: [fallback, night], selected: 1});
  assert.deepEqual(lists, [display, fallback]);
});

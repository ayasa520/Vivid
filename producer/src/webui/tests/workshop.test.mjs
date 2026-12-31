import assert from 'node:assert/strict';
import test from 'node:test';
import {hasWorkshopLibrary, workshopLinks, workshopPages, workshopProject, workshopStrings} from '../workshop.mjs';
import {changedFilters, workshopTag} from '../workshop-filters.mjs';

const id = '9007199254740993';
const root = '/media/Data/Steam/steamapps/workshop/content/431960';
const project = {path: root + '/' + id};

test('open the item directly in Steam with a separate browser fallback', () => {
  assert.deepEqual(workshopLinks(id), {
    steam: 'steam://url/CommunityFilePage/9007199254740993',
    web: 'https://steamcommunity.com/sharedfiles/filedetails/?id=9007199254740993',
  });
});

test('link targets must be decimal file IDs, never arbitrary protocol commands', () => {
  for (const value of [null, 1234, '0', '01', '1/?q=2', 'steam://other', '18446744073709551615'])
    assert.throws(() => workshopLinks(value), TypeError);
});

test('only a real Workshop path matches, regardless of copied manifest metadata', () => {
  const other = {path: '/other/SteamApps/Workshop/Content/431960/' + id};
  const unrelated = [{path: '/downloads/' + id, workshopId: id}, {path: project.path + '1'}];
  assert.equal(workshopProject(unrelated, id), undefined);
  assert.equal(workshopProject([...unrelated, project, other], id), project);
  assert.equal(workshopProject([other], id), other);
});

test('watch a configured Steam library or its Workshop folder', () => {
  assert.equal(hasWorkshopLibrary([{type: 'steam', path: '/steam'}]), true);
  assert.equal(hasWorkshopLibrary([{type: 'folder', path: root + '/'}]), true);
  assert.equal(hasWorkshopLibrary([{type: 'folder', path: '/tmp/431960'}]), false);
  assert.equal(hasWorkshopLibrary([]), false);
});

test('the two Workshop translations have the same entries and substitutions', () => {
  const english = workshopStrings.en;
  const chinese = workshopStrings['zh-CN'];
  assert.deepEqual(Object.keys(chinese).sort(), Object.keys(english).sort());
  for (const key of Object.keys(english))
    assert.deepEqual(chinese[key].match(/\{\w+\}/g), english[key].match(/\{\w+\}/g), key);
});

test('only send changed filters, preserving explicit empty groups and canonical order', () => {
  const groups = {features: ['Approved', 'HDR'], genres: ['Nature', 'Anime'], ratings: ['Everyone', 'Mature']};
  const defaults = {...groups, features: [], ratings: ['Everyone']};
  assert.deepEqual(changedFilters(groups, defaults, defaults), {});
  const changes = {features: ['HDR', 'Approved'], genres: [], ratings: ['Mature']};
  assert.deepEqual(changedFilters(groups, defaults, changes), {...changes, features: ['Approved', 'HDR']});
  assert.deepEqual(changedFilters(groups, defaults, {...defaults, genres: ['Anime', 'Nature']}), {});
});

test('localize Workshop tags without changing the query values', () => {
  const t = key => workshopStrings['zh-CN'][key];
  assert.equal(workshopTag('Approved', t), '精选');
  assert.equal(workshopTag('Audio responsive', t), '音频响应');
  assert.equal(workshopTag('Dual 3840 x 1080', t), '双屏 3840 × 1080');
  assert.equal(workshopTag('Portrait Standard Definition', t), '竖屏 标清');
  assert.equal(workshopTag('HDR', t), 'HDR');
});

test('show bounded page numbers and keep both ends reachable', () => {
  assert.deepEqual(workshopPages(1, 0), []);
  assert.deepEqual(workshopPages(2, 3), [1, 2, 3]);
  assert.deepEqual(workshopPages(1, 1000), [1, 2, 3, 4, 5, null, 1000]);
  assert.deepEqual(workshopPages(20, 1000), [1, null, 18, 19, 20, 21, 22, null, 1000]);
  assert.deepEqual(workshopPages(1000, 1000), [1, null, 996, 997, 998, 999, 1000]);
});

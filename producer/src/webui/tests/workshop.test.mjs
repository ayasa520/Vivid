import assert from 'node:assert/strict';
import test from 'node:test';
import {hasWorkshopLibrary, workshopLinks, workshopProject, workshopStrings} from '../workshop.mjs';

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

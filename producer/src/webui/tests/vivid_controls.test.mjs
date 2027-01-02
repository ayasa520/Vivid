import assert from 'node:assert/strict';
import test from 'node:test';

import {popupPlacement} from '../vivid-controls.mjs';

const viewport = {left: 0, top: 0, width: 640, height: 480};
const button = {left: 40, right: 200, top: 250, bottom: 284};
const menu = {width: 210, height: 140};

test('an ordinary select opens below and a playlist button prefers above', () => {
  assert.deepEqual(popupPlacement(button, menu, viewport),
    {left: 40, top: 290, height: 140, above: false});
  assert.deepEqual(popupPlacement(button, menu, viewport, {above: true}),
    {left: 40, top: 104, height: 140, above: true});
});

test('a menu flips when its preferred side would clip it', () => {
  const bottom = {...button, top: 422, bottom: 456};
  const top = {...button, top: 20, bottom: 54};
  assert.deepEqual(popupPlacement(bottom, menu, viewport),
    {left: 40, top: 276, height: 140, above: true});
  assert.deepEqual(popupPlacement(top, menu, viewport, {above: true}),
    {left: 40, top: 60, height: 140, above: false});
});

test('a long list scrolls on the roomier side and stays inside the visible viewport', () => {
  const visible = {left: 50, top: 110, width: 360, height: 250};
  const size = {width: 540, height: 900};
  const far = {...button, left: 300, right: 410};
  assert.deepEqual(popupPlacement(far, size, visible),
    {left: 58, top: 118, height: 126, above: true});
  const high = {...far, top: 150, bottom: 184};
  assert.deepEqual(popupPlacement(high, size, visible, {above: true, end: true}),
    {left: 58, top: 190, height: 162, above: false});
});

test('end alignment and edge clamping work for wide menus', () => {
  const edge = {...button, left: 500, right: 624};
  assert.equal(popupPlacement(edge, menu, viewport).left, 422);
  assert.equal(popupPlacement(edge, menu, viewport, {end: true}).left, 414);
  assert.equal(popupPlacement(button, menu, viewport, {end: true}).left, 8);
});

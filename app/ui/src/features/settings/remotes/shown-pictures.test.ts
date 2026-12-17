import { describe, expect, it } from 'vitest';
import { OFF_ID } from './binding-source';
import type { MapContext } from './button-map';
import { DRAWINGS, GESTURE_PAD, KEYBOARD, NUMBER_PAD, type RemoteModel } from './remote-drawings';
import { shownPictures } from './shown-pictures';

const context = (change: Partial<MapContext>): MapContext => ({
  scope: 'activity',
  activityId: '1',
  deviceId: '',
  layer: '',
  ...change,
});
const activity = context({});
const off = context({ activityId: OFF_ID });
// The page keeps the picked activity while it shows a device or a layer.
const device = context({ scope: 'device', deviceId: '2' });
const layer = context({ scope: 'layer', layer: 'red' });
const noLayer = context({ scope: 'layer' });

describe('shownPictures', () => {
  const touch = DRAWINGS.touch;

  it.each([
    ['an activity', activity, true, true, [touch, NUMBER_PAD, GESTURE_PAD]],
    ['Off', off, false, false, [touch]],
    ['a device page', device, false, false, [touch]],
    ['a key layer', layer, true, false, [touch, NUMBER_PAD]],
    ['the layers with none picked', noLayer, false, false, [touch]],
  ])('shows a touch remote in %s', (_, at, numpad, gestures, drawings) => {
    expect(shownPictures('touch', false, at, false)).toEqual({ numpad, gestures, drawings });
  });

  it('keeps the gesture section, without its picture, on a remote with no gesture screen', () => {
    expect(shownPictures('touch', false, activity, true)).toEqual({
      numpad: true,
      gestures: true,
      drawings: [touch, NUMBER_PAD],
    });
  });

  it.each([
    ['an activity', activity],
    ['a key layer', layer],
  ])('shows no pad for a headless touch remote in %s', (_, at) => {
    expect(shownPictures('touch', true, at, false)).toEqual({
      numpad: false,
      gestures: false,
      drawings: [touch],
    });
  });

  it.each<[RemoteModel, object[]]>([
    ['companion', [DRAWINGS.companion]],
    ['smart_control', [DRAWINGS.smart_control]],
    ['smart_keyboard', [DRAWINGS.smart_keyboard, KEYBOARD]],
  ])('shows the same pictures for a %s in every context', (model, drawings) => {
    for (const at of [activity, off, device, layer, noLayer]) {
      expect(shownPictures(model, false, at, false)).toEqual({
        numpad: false,
        gestures: false,
        drawings,
      });
    }
  });
});

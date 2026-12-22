import { OFF_ID } from './binding-source';
import type { MapContext } from './button-map';
import {
  DRAWINGS,
  GESTURE_PAD,
  KEYBOARD,
  NUMBER_PAD,
  type RemoteDrawing,
  type RemoteModel,
} from './remote-drawings';

export interface ShownPictures {
  /** The number pad: a page of a running activity's screen, or a key layer's number keys. */
  numpad: boolean;
  /** The section of the gesture screen, which says so when the remote has none. */
  gestures: boolean;
  /** Every picture with keys the page shows now. */
  drawings: RemoteDrawing[];
}

/**
 * Which pictures the button map shows for a remote in a context. The view draws them and a key
 * pressed on the remote is matched to their keys, so both follow this one rule.
 */
export function shownPictures(
  model: RemoteModel,
  headless: boolean,
  at: MapContext,
  gesturesMissing: boolean,
): ShownPictures {
  const touch = model === 'touch' && !headless;
  const gestures = touch && at.scope === 'activity' && at.activityId !== OFF_ID;
  const numpad = gestures || (touch && at.scope === 'layer' && at.layer !== '');
  return {
    numpad,
    gestures,
    drawings: [
      DRAWINGS[model],
      ...(numpad ? [NUMBER_PAD] : []),
      ...(gestures && !gesturesMissing ? [GESTURE_PAD] : []),
      ...(model === 'smart_keyboard' ? [KEYBOARD] : []),
    ],
  };
}

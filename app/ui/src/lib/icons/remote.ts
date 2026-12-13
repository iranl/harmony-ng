import type { IconWeights } from './phosphor';

/**
 * A remote control, which Phosphor does not have (discussion #433), drawn for the app on Phosphor's
 * grid: 256 units, a 16-unit stroke, outer corners of 24 and inner ones of 8, as `device-mobile`.
 * One path per shape. A hole is in the same path as the shape around it and winds the other way,
 * so the default non-zero fill rule leaves it empty.
 */
export const remoteIcon: IconWeights = {
  regular: [
    // the body's outline
    'M88,16H168A24,24,0,0,1,192,40V216A24,24,0,0,1,168,240H88A24,24,0,0,1,64,216V40A24,24,0,0,1,88,16Z' +
      'M88,32A8,8,0,0,0,80,40V216A8,8,0,0,0,88,224H168A8,8,0,0,0,176,216V40A8,8,0,0,0,168,32Z',
    // the main key, a ring
    'M128,52A28,28,0,0,1,128,108A28,28,0,0,1,128,52ZM128,68A12,12,0,0,0,128,92A12,12,0,0,0,128,68Z',
    // two keys and a bar
    'M104,136A12,12,0,0,1,104,160A12,12,0,0,1,104,136Z',
    'M152,136A12,12,0,0,1,152,160A12,12,0,0,1,152,136Z',
    'M112,188H144A8,8,0,0,1,144,204H112A8,8,0,0,1,112,188Z',
  ],
  fill: [
    // the body solid, the ring, the two keys and the bar cut out
    'M88,16H168A24,24,0,0,1,192,40V216A24,24,0,0,1,168,240H88A24,24,0,0,1,64,216V40A24,24,0,0,1,88,16Z' +
      'M128,52A28,28,0,0,0,128,108A28,28,0,0,0,128,52Z' +
      'M104,136A12,12,0,0,0,104,160A12,12,0,0,0,104,136Z' +
      'M152,136A12,12,0,0,0,152,160A12,12,0,0,0,152,136Z' +
      'M112,188A8,8,0,0,0,112,204H144A8,8,0,0,0,144,188Z',
    // the main key's centre, inside the ring's hole
    'M128,68A12,12,0,0,1,128,92A12,12,0,0,1,128,68Z',
  ],
};

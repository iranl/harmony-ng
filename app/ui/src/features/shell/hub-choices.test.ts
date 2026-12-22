import { describe, expect, it } from 'vitest';
import { hubChoices } from './hub-choices';

const den = { id: 'hub-a', name: 'Den', url: 'http://10.0.0.5:8089' };
const study = { id: 'hub-b', name: 'Study', url: 'http://10.0.0.6:8089' };

describe('hubChoices', () => {
  it('lists the saved Hubs and marks the active one', () => {
    expect(hubChoices({ hubs: [den, study], activeId: 'hub-b' }, null)).toEqual([
      { id: 'hub-a', name: 'Den', active: false },
      { id: 'hub-b', name: 'Study', active: true },
    ]);
  });

  it("puts the page's own Hub first", () => {
    expect(hubChoices({ hubs: [den], activeId: null }, 'This Hub')).toEqual([
      { id: null, name: 'This Hub', active: true },
      { id: 'hub-a', name: 'Den', active: false },
    ]);
  });

  it('is empty when there is a single Hub', () => {
    expect(hubChoices({ hubs: [den], activeId: 'hub-a' }, null)).toEqual([]);
    expect(hubChoices({ hubs: [], activeId: null }, 'This Hub')).toEqual([]);
  });
});

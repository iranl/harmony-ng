import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { Names } from './button-map';
import ScreenButtonSheet from './ScreenButtonSheet.svelte';

const names: Names = {
  devices: [
    {
      id: '2001',
      name: 'Receiver',
      type: 'IR',
      commands: [{ name: 'VolumeUp' }],
    },
  ],
  activities: [],
};

describe('ScreenButtonSheet', () => {
  it('calls onmultipress when clicking the multi-press button on an existing command', async () => {
    const user = userEvent.setup();
    const onmultipress = vi.fn();
    render(ScreenButtonSheet, {
      props: {
        button: { label: 'Vol +', deviceId: '2001', command: 'VolumeUp' },
        isNew: false,
        at: { scope: 'activity', activityId: '1001' },
        names,
        deviceId: '2001',
        error: null,
        onsave: vi.fn(),
        onclose: vi.fn(),
        onmultipress,
      },
    });

    await user.click(screen.getByRole('button', { name: /Long|Double|Multi/i }));
    expect(onmultipress).toHaveBeenCalledTimes(1);
  });
});

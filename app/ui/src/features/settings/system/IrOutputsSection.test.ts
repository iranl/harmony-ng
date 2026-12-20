import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { mockHubHttp } from '../../../test/mock-hub-http';
import IrOutputsSection from './IrOutputsSection.svelte';

const devices: Device[] = [
  { id: '1', name: 'Projector', type: 'Television', controlPort: 1 << 3, commands: [] },
  {
    id: '2',
    name: 'Denon AVR',
    type: 'Audio',
    controlPort: 1 | (1 << 5),
    commands: [
      { name: 'PowerOn', port: 1 << 4 },
      { name: 'PowerOff', port: 1 << 4 },
    ],
  },
  { id: '3', name: 'Apple TV', type: 'plugin:apple-tv', plugin: 'apple-tv', commands: [] },
];

describe('IrOutputsSection', () => {
  it('lists all 7 Pro 2400 outputs with matching device assignments and pulses one jack', async () => {
    const user = userEvent.setup();
    const http = mockHubHttp(
      async () => ({}),
      async () => ({ ok: true }),
    );

    render(IrOutputsSection, {
      props: { http, outputs: 7, devices },
    });

    expect(screen.getByText('Hub')).toBeInTheDocument();
    expect(screen.getByText('Blaster 3')).toBeInTheDocument();
    expect(screen.getByText('Blaster 6')).toBeInTheDocument();
    expect(screen.getByText('Projector')).toBeInTheDocument();
    expect(screen.getAllByText('Denon AVR')).toHaveLength(2);
    expect(screen.getByText('Denon AVR (2 commands)')).toBeInTheDocument();
    expect(screen.queryByText('Apple TV')).not.toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: 'Pulse Blaster 3' }));
    expect(http.post).toHaveBeenCalledWith('/api/ir-raw', {
      frequency: 38000,
      timings: [20000, -20000, 20000, -20000],
      port: 8,
      repeats: 4,
    });
  });

  it('lists 3 outputs on a standard Hub', () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({}),
    );
    render(IrOutputsSection, { props: { http, outputs: 3, devices: [] } });
    expect(screen.getByText('Hub')).toBeInTheDocument();
    expect(screen.getByText('Blaster 2')).toBeInTheDocument();
    expect(screen.queryByText('Blaster 3')).not.toBeInTheDocument();
  });
});

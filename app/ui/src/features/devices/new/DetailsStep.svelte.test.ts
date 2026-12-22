import { cleanup, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { mockHubHttp } from '../../../test/mock-hub-http';
import DetailsStep from './DetailsStep.svelte';
import { newDeviceDraft, type DeviceDraft } from './draft';
import type { PluginTypes } from './plugin-types.svelte';

let mockIrOutputs = 3;
vi.mock('../../../lib/services/hub.svelte', () => ({
  getHub: () => ({ snapshot: { hub: { ir_outputs: mockIrOutputs } } }),
}));

const plugins: PluginTypes = {
  types: [],
  offers: [],
  loading: false,
  failed: false,
  find: () => undefined,
  load: async () => {},
} as unknown as PluginTypes;

function renderStep(overrides: Partial<DeviceDraft>) {
  const http = mockHubHttp(
    async () => ({}),
    async () => ({}),
  );
  const draft = $state<DeviceDraft>({ ...newDeviceDraft(), ...overrides });
  render(DetailsStep, {
    props: {
      http,
      draft,
      plugins,
      showErrors: false,
      canInstall: false,
      installing: null,
      onoffer: vi.fn(),
    },
  });
  return draft;
}

describe('DetailsStep', () => {
  it('shows the IR blasters selector for IR and Combined+IR devices only', () => {
    mockIrOutputs = 3;
    const first = renderStep({ kind: 'IR' });
    expect(screen.getByRole('combobox', { name: 'IR blasters' })).toBeInTheDocument();
    expect(first.controlPort).toBe(0x7f);

    cleanup();
    renderStep({ kind: 'Combined', transports: ['ir', 'tcp'] });
    expect(screen.getByRole('combobox', { name: 'IR blasters' })).toBeInTheDocument();

    for (const overrides of [
      { kind: 'BT' as const },
      { kind: 'TCP' as const },
      { kind: 'Combined' as const, transports: ['tcp' as const] },
    ]) {
      cleanup();
      renderStep(overrides);
      expect(screen.queryByRole('combobox', { name: 'IR blasters' })).not.toBeInTheDocument();
      expect(screen.queryByRole('button', { name: 'Hub' })).not.toBeInTheDocument();
    }
  });

  it('shows 7 output chips with All and None on a Hub Pro 2400', async () => {
    mockIrOutputs = 7;
    const user = userEvent.setup();
    const draft = renderStep({ kind: 'IR', controlPort: 0x7f });

    expect(screen.getByRole('button', { name: 'Hub' })).toHaveAttribute('aria-pressed', 'true');
    for (let i = 1; i <= 6; i++) {
      expect(screen.getByRole('button', { name: `Blaster ${i}` })).toHaveAttribute(
        'aria-pressed',
        'true',
      );
    }

    await user.click(screen.getByRole('button', { name: 'None' }));
    expect(draft.controlPort).toBe(0);
    expect(screen.getByRole('button', { name: 'Hub' })).toHaveAttribute('aria-pressed', 'false');
    await user.click(screen.getByRole('button', { name: 'All' }));
    expect(draft.controlPort).toBe(0x7f);
    expect(screen.getByRole('button', { name: 'Blaster 6' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
  });
});

<script lang="ts" module>
  /**
   * The Home Assistant levels whose icon can be chosen for the touchscreen remotes, in the order
   * of RF_MSG_HA_BRIDGE (docs/HARMONY_RF_PROTOCOL.md 5.3): the "Home Assistant" row, then each
   * kind. `standard` is the Hub's file of the stock image the remote draws without a choice (a
   * theme may draw its own instead).
   */
  export const HA_ICON_LEVELS = [
    { id: 'homeassistant', group: '', standard: 'home.png' },
    { id: 'ha_light', group: 'light', standard: 'bulb_on.png' },
    { id: 'ha_switch', group: 'switch', standard: 'plug_on.png' },
    { id: 'ha_input_boolean', group: 'input_boolean', standard: 'power_on.png' },
    { id: 'ha_cover', group: 'cover', standard: 'blinds_on.png' },
    { id: 'ha_fan', group: 'fan', standard: '9CCF9A96-B984-4AEB-9227-9B565FF74E06_on.png' },
    {
      id: 'ha_media_player',
      group: 'media_player',
      standard: '72D0AAB4-2ED8-4644-84D2-0031BDAE356E_small.png',
    },
    { id: 'ha_scene', group: 'scene', standard: 'power_on.png' },
  ] as const;

  export type HaIconLevel = (typeof HA_ICON_LEVELS)[number];

  /** The levels this Hub's exported devices use: the row always, the kinds it has. */
  export function shownLevels(groups: readonly string[]): HaIconLevel[] {
    return HA_ICON_LEVELS.filter((level) => level.group === '' || groups.includes(level.group));
  }
</script>

<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import IconPicker, { type IconPickerHttp } from '../../../lib/components/IconPicker.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { iconFileLabel } from '../../../lib/icons/icon-catalog';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { Device } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { drawDeviceIcon } from '../../devices/device-icons';

  /**
   * The icons the touchscreen remotes draw for Home Assistant (docs/API.md 12.6,
   * `/api/ha-bridge/icons`): the "Home Assistant" row of the device list and each kind of
   * exported device without an icon of its own. Chosen from the Hub's icons, as a device's are;
   * Default goes back to the remote's own. Shown only when the Hub has Home Assistant devices
   * and gives its choices. Hub-wide: it acts at once, apart from the page's Save bar.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post' | 'baseUrl'>;
    devices: readonly Device[];
    snackbar?: Pick<SnackbarService, 'show'>;
    /** The icon picker's Hub (its lists, images and uploads); the app's by default. */
    pickerHttp?: IconPickerHttp;
  }

  let { http, devices, snackbar = appSnackbar(), pickerHttp }: Props = $props();

  const titles: Readonly<Record<HaIconLevel['id'], MessageKey>> = {
    homeassistant: 'ha_icons.row',
    ha_light: 'ha_icons.light',
    ha_switch: 'ha_icons.switch',
    ha_input_boolean: 'ha_icons.input_boolean',
    ha_cover: 'ha_icons.cover',
    ha_fan: 'ha_icons.fan',
    ha_media_player: 'ha_icons.media_player',
    ha_scene: 'ha_icons.scene',
  };

  /** The icons chosen, by level; null until the Hub gives them. */
  let chosen = $state<Record<string, string> | null>(null);
  let busy = $state<string | null>(null);
  let picking = $state<HaIconLevel | null>(null);

  const groups = $derived(
    devices
      .filter((device) => String(device.type ?? '').toLowerCase() === 'homeassistant')
      .flatMap(({ group }) => group || []),
  );
  const used = $derived(groups.length > 0);

  function imageUrl(file: string): string {
    return `${http.baseUrl}/assets/icons/${encodeURIComponent(file)}`;
  }

  function readIcons(reply: unknown): Record<string, string> {
    const icons = (reply as { icons?: unknown } | null)?.icons;
    if (!icons || typeof icons !== 'object') return {};
    return Object.fromEntries(
      Object.entries(icons).filter(([, value]) => typeof value === 'string' && value !== ''),
    ) as Record<string, string>;
  }

  $effect(() => {
    if (!used) return;
    http
      .get<unknown>('/api/ha-bridge/icons')
      .then((reply) => (chosen = readIcons(reply)))
      .catch(() => undefined);
  });

  async function save(level: HaIconLevel, file: string): Promise<void> {
    busy = level.id;
    try {
      const reply = await http.post<unknown>('/api/ha-bridge/icons', {
        icons: { [level.id]: file },
      });
      chosen = readIcons(reply);
      snackbar.show(t(file ? 'ha_icons.saved' : 'ha_icons.reset_done'));
    } catch (error) {
      showFailure(snackbar, t('ha_icons.save_failed', { error: errorMessage(error) }));
    } finally {
      busy = null;
    }
  }
</script>

{#if used && chosen}
  <section class="group ha-icons">
    <SectionLabel label={t('ha_icons.title')} id="rs-ha-icons" />
    <p class="hint">{t('ha_icons.hint')}</p>
    <ListGroup labelledby="rs-ha-icons">
      {#each shownLevels(groups) as level (level.id)}
        {@const file = chosen[level.id]}
        <ListRow
          title={t(titles[level.id])}
          subtitle={file ? iconFileLabel(file) : t('ha_icons.standard')}
          chevron
          disabled={busy !== null}
          onclick={() => (picking = level)}
        >
          {#snippet leading()}
            <span class="frame" aria-hidden="true">
              <img src={imageUrl(file ?? level.standard)} alt="" />
            </span>
          {/snippet}
          {#snippet trailing(titleId)}
            {#if file}
              <Button
                variant="text"
                size="small"
                context={titleId}
                disabled={busy !== null}
                loading={busy === level.id}
                onclick={() => void save(level, '')}
              >
                {t('ha_icons.reset')}
              </Button>
            {/if}
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  </section>

  <Sheet
    open={picking !== null}
    title={picking ? t(titles[picking.id]) : ''}
    closeLabel={t('actions.close')}
    onclose={() => (picking = null)}
  >
    {#if picking}
      <IconPicker
        label={t(titles[picking.id])}
        choices={[]}
        choicesCategory="devices"
        value={chosen?.[picking.id] ?? ''}
        draw={drawDeviceIcon}
        http={pickerHttp}
        onchange={(file) => {
          // the level before the sheet closes: closing clears it
          const level = picking;
          picking = null;
          if (level) void save(level, file);
        }}
      />
    {/if}
  </Sheet>
{/if}

<style>
  .hint {
    margin: 0 0 var(--space-2);
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .frame {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    inline-size: 32px;
    block-size: 32px;
    border-radius: 6px;
    background: #1c2026;
  }

  .frame img {
    max-inline-size: 28px;
    max-block-size: 28px;
  }
</style>

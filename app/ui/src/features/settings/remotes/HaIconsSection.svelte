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
    { id: 'ha_climate', group: 'climate', standard: 'thermostat_on.png' },
  ] as const;

  export type HaIconLevel = (typeof HA_ICON_LEVELS)[number];

  /** The levels this Hub's exported devices use: the row always, the kinds it has. */
  export function shownLevels(groups: readonly string[]): HaIconLevel[] {
    return HA_ICON_LEVELS.filter((level) => level.group === '' || groups.includes(level.group));
  }
</script>

<script lang="ts">
  import { tick, untrack } from 'svelte';
  import { SvelteSet } from 'svelte/reactivity';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import HubImage from '../../../lib/components/HubImage.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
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
  import { iconFileKey } from '../../../lib/icons/icon-catalog';
  import { storedIconName } from '../../../lib/icons/icon-name.svelte';
  import { getHaIcons, setHaIcons, type HaBridgeIcons } from '../../../lib/services/ha-bridge';
  import { HubError, type HubHttpClient } from '../../../lib/services/http';
  import type { Device } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { drawDeviceIcon } from '../../devices/device-icons';

  /**
   * The icons the touchscreen remotes draw for Home Assistant (docs/API.md 12.6,
   * `/api/ha-bridge/icons`): the "Home Assistant" row of the device list and each kind of
   * exported device without an icon of its own. Chosen from the Hub's icons, as a device's are;
   * Default goes back to the remote's own. Shown only when the Hub has Home Assistant devices
   * and knows the route. Hub-wide: "Use this icon" and Default act at once, apart from the page's
   * Save bar.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    devices: readonly Device[];
    snackbar?: Pick<SnackbarService, 'show'>;
    /** The Hub of the images and of the icon picker (its lists, uploads); the app's by default. */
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
    ha_climate: 'ha_icons.climate',
  };

  /** The icons chosen, by level; null until the Hub gives them. */
  let chosen = $state.raw<HaBridgeIcons['icons'] | null>(null);
  let loadError = $state('');
  /** The level being saved, one at a time: its rows stay enabled, so the focus stays on them. */
  let busy = $state<string | null>(null);
  let picking = $state.raw<HaIconLevel | null>(null);
  /** The icon picked in the open sheet, saved by its button. */
  let draft = $state('');
  /** Moves on when the picker closes: an uploaded icon may be another picture at its old address. */
  let revision = $state(Date.now());
  /** Images that did not load: the app's own drawing is shown instead. */
  const broken = new SvelteSet<string>();
  let reads = 0;

  const groups = $derived(
    devices
      .filter((device) => String(device.type ?? '').toLowerCase() === 'homeassistant')
      .flatMap(({ group }) => group || []),
  );
  const used = $derived(groups.length > 0);

  /** A chosen icon's address has the revision: the Hub serves the files as `immutable`. */
  function imageOf(level: HaIconLevel, file: string | undefined): string {
    const path = `/assets/icons/${encodeURIComponent(file || level.standard)}`;
    return file ? `${path}?v=${revision}` : path;
  }

  async function load(): Promise<void> {
    const run = ++reads;
    loadError = '';
    try {
      const { icons } = await getHaIcons(http);
      if (run !== reads) return;
      broken.clear();
      chosen = icons;
    } catch (error) {
      if (run !== reads) return;
      chosen = null;
      // An older Hub does not know the route: there is nothing to choose.
      if (!(error instanceof HubError && error.status === 404)) loadError = errorMessage(error);
    }
  }

  $effect(() => {
    if (!used) return;
    void http;
    untrack(() => void load());
  });

  /** True once the Hub has the icons and sends them to the remotes. */
  async function save(icons: Record<string, string>, message: MessageKey): Promise<boolean> {
    if (busy !== null) return false;
    busy = Object.keys(icons)[0] ?? '';
    try {
      const reply = await setHaIcons(http, icons);
      // A read still on its way is older than this answer.
      reads++;
      chosen = reply.icons;
      snackbar.show(t(message));
      return true;
    } catch (error) {
      showFailure(snackbar, t('ha_icons.save_failed', { error: errorMessage(error) }));
      return false;
    } finally {
      busy = null;
    }
  }

  function pick(level: HaIconLevel): void {
    if (busy !== null) return;
    draft = chosen?.[level.id] ?? '';
    picking = level;
  }

  function closePicker(): void {
    picking = null;
    revision = Date.now();
  }

  function useDraft(): void {
    const level = picking;
    if (!level || !draft || busy !== null) return;
    closePicker();
    void save({ [level.id]: draft }, 'ha_icons.saved');
  }

  /** The levels that had the deleted icon go back to the standard one: the Hub keeps its name. */
  function forgetDeleted(file: string): void {
    const deleted = iconFileKey(file);
    if (iconFileKey(draft) === deleted) draft = '';
    const levels = Object.entries(chosen ?? {}).filter(([, icon]) => iconFileKey(icon) === deleted);
    if (levels.length === 0) return;
    void save(Object.fromEntries(levels.map(([id]) => [id, ''])), 'ha_icons.reset_done');
  }

  /** The Default button goes with the choice: its row takes the focus it had. */
  async function reset(level: HaIconLevel, button: HTMLElement): Promise<void> {
    const row = button.closest('li')?.querySelector('button');
    if (!(await save({ [level.id]: '' }, 'ha_icons.reset_done'))) return;
    await tick();
    if (document.activeElement === document.body) row?.focus();
  }
</script>

{#if used && (chosen || loadError)}
  <section class="group ha-icons">
    <SectionLabel label={t('ha_icons.title')} id="rs-ha-icons" />
    {#if chosen}
      <p class="hint">{t('ha_icons.hint')}</p>
      <ListGroup labelledby="rs-ha-icons">
        {#each shownLevels(groups) as level (level.id)}
          {@const file = chosen[level.id]}
          {@const image = imageOf(level, file)}
          <ListRow
            title={t(titles[level.id])}
            subtitle={file ? storedIconName(file) : t('ha_icons.standard')}
            chevron
            onclick={() => pick(level)}
          >
            {#snippet leading()}
              <span class="frame" class:drawn={broken.has(image)} aria-hidden="true">
                {#if broken.has(image)}
                  <Icon paths={drawDeviceIcon(file || level.standard)} />
                {:else}
                  <HubImage
                    src={image}
                    alt=""
                    size={28}
                    http={pickerHttp}
                    onerror={() => broken.add(image)}
                  />
                {/if}
              </span>
            {/snippet}
            {#snippet trailing(titleId)}
              {#if file}
                <Button
                  variant="text"
                  size="small"
                  context={titleId}
                  loading={busy === level.id}
                  onclick={(event) => void reset(level, event.currentTarget as HTMLElement)}
                >
                  {t('ha_icons.reset')}
                </Button>
              {/if}
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {:else}
      <Banner
        tone="error"
        message={t('ha_icons.load_failed', { error: loadError })}
        action={{ label: t('actions.retry'), onclick: () => void load() }}
      />
    {/if}
  </section>

  <Sheet
    open={picking !== null}
    title={picking ? t(titles[picking.id]) : ''}
    closeLabel={t('actions.close')}
    onclose={closePicker}
  >
    {#if picking}
      <div class="picking">
        <IconPicker
          label={t(titles[picking.id])}
          choices={[]}
          choicesCategory="devices"
          value={draft}
          draw={drawDeviceIcon}
          http={pickerHttp}
          {snackbar}
          onchange={(file) => (draft = file)}
          ondeleted={forgetDeleted}
        />
        <!-- The arrow keys pick as they move through the icons: only this button saves. -->
        <div class="use">
          <Button disabled={!draft} loading={busy !== null} onclick={useDraft}>
            {t('ha_icons.use')}
          </Button>
        </div>
      </div>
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

  /* A drawing has the row's own colour. */
  .frame.drawn {
    background: none;
  }

  /* Always in view under the icons, which go on for many screens. It covers the sheet's own space at
   * the bottom too, where the icons would show under it. */
  .use {
    --sheet-end: calc(var(--space-5) + env(safe-area-inset-bottom, 0px));

    position: sticky;
    bottom: calc(-1 * var(--sheet-end));
    z-index: 1;
    display: grid;
    margin-block-end: calc(-1 * var(--sheet-end));
    padding-block: var(--space-3) var(--sheet-end);
    background: var(--card);
  }

  /* An icon the keyboard reaches scrolls clear of the button. */
  .picking :global(input[type='radio']) {
    scroll-margin-block: calc(var(--touch-min) + 2 * var(--space-3) + 80px);
  }
</style>

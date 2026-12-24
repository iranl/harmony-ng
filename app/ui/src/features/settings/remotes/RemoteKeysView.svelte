<script lang="ts">
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { loadRemoteRenderer, RemoteScreenView } from '../../../lib/services/remote-renderer';
  import type {
    Activity,
    Device,
    RemoteSlotConfig,
    RemoteSlotMap,
  } from '../../../lib/services/types';
  import { OFF_ID, type StartPage } from './binding-source';
  import type { MapContext } from './button-map';
  import RemotePicture, { type KeyState } from './RemotePicture.svelte';
  import PadSection from './PadSection.svelte';
  import { DRAWINGS, GESTURE_PAD, NUMBER_PAD, type RemoteModel } from './remote-drawings';
  import ScreenPreview from './ScreenPreview.svelte';
  import { shownPictures } from './shown-pictures';

  /**
   * The remote's keys as pictures (docs/UI_INVENTORY.md 11.3.06 to 11.3.10 and the slot view of
   * 11.3.17): the remote, the number pad and the gesture screen of an activity on a touch remote,
   * and the screen preview with its view bar.
   */
  interface Props {
    model: RemoteModel;
    /** A touch remote set to headless has no screen: no preview, no number pad, no gestures. */
    headless: boolean;
    at: MapContext;
    keys: (id: string) => KeyState;
    selected: string | null;
    onselect: (id: string) => void;
    /** The key held down on the physical remote, lit in whichever picture draws it. */
    pressed?: string | null;
    /** The slot's remote reported it has no gesture screen (an older software). */
    gesturesMissing: boolean;
    /** The remote's own number pad setting, which turns the pad off in every activity. */
    numpadEnabled: boolean;
    /** The edited activity's number pad options. */
    numpadDisabled: boolean;
    numpadDevice: string;
    onnumpad: (option: 'numpadDisabled' | 'numpadDevice', value: boolean | string) => void;
    /** The page the activity opens on (startPage): its commands, number pad or favourites. */
    startPage: StartPage;
    onstartpage: (page: StartPage) => void;
    http: Pick<HubHttpClient, 'get' | 'baseUrl'>;
    activities: readonly Activity[];
    devices: readonly Device[];
    remoteMap: RemoteSlotMap;
    config: RemoteSlotConfig;
    loadRenderer?: typeof loadRemoteRenderer;
  }

  let {
    model,
    headless,
    at,
    keys,
    selected,
    onselect,
    pressed = null,
    gesturesMissing,
    numpadEnabled,
    numpadDisabled,
    numpadDevice,
    onnumpad,
    startPage,
    onstartpage,
    http,
    activities,
    devices,
    remoteMap,
    config,
    loadRenderer,
  }: Props = $props();

  const touch = $derived(model === 'touch' && !headless);
  const shown = $derived(shownPictures(model, headless, at, gesturesMissing));

  type BarView = Exclude<RemoteScreenView, 'device'>;
  let ready = $state(false);
  /** A view picked in the bar; until then the screen follows what the page edits. */
  let picked = $state<{ view: BarView; context: string } | null>(null);
  const context = $derived(`${at.scope}:${at.scope === 'device' ? at.deviceId : at.activityId}`);
  const followed = $derived<BarView>(
    at.scope === 'device' ? 'devices' : at.activityId === OFF_ID ? 'activities' : 'commands',
  );
  const view = $derived(picked?.context === context ? picked.view : followed);
  const views = $derived([
    { id: 'activities', label: t('remote_map.view_activities') },
    { id: 'commands', label: t('remote_map.view_buttons') },
    { id: 'devices', label: t('remote_map.view_devices') },
  ]);
</script>

<div class="keys">
  <RemotePicture
    drawing={DRAWINGS[model]}
    label={t('remote_map.picture_label')}
    {keys}
    {selected}
    {onselect}
    {pressed}
  >
    {#snippet screen()}
      {#if touch}
        <ScreenPreview
          {http}
          bind:ready
          {view}
          {activities}
          {devices}
          {remoteMap}
          activityId={at.scope === 'activity' ? at.activityId : OFF_ID}
          deviceId={at.scope === 'device' ? at.deviceId : null}
          {config}
          load={loadRenderer}
        />
      {:else}
        <p class="headless">{t('remote_map.headless')}</p>
      {/if}
    {/snippet}
  </RemotePicture>

  {#if ready}
    <SegmentedTabs
      label={t('remote_map.view_bar')}
      segments={views}
      selected={view}
      onselect={(id) => (picked = { view: id as BarView, context })}
    />
  {/if}

  {#if shown.numpad}
    <PadSection
      label={t('remote_map.numpad')}
      hint={t('remote_map.numpad_hint')}
      drawing={NUMBER_PAD}
      {keys}
      {selected}
      {onselect}
      {pressed}
    >
      {#if at.scope === 'activity'}
        <SwitchRow
          label={t('remote_map.numpad_on')}
          description={numpadEnabled ? undefined : t('remote_map.numpad_off_remote')}
          checked={numpadEnabled && !numpadDisabled}
          disabled={!numpadEnabled}
          onchange={(on) => onnumpad('numpadDisabled', !on)}
        />
        <SelectField
          label={t('remote_map.start_page')}
          hint={t('remote_map.start_page_hint')}
          value={startPage}
          options={[
            { value: 'commands', label: t('remote_map.start_page_commands') },
            { value: 'numpad', label: t('remote_map.start_page_numpad') },
            { value: 'favorites', label: t('remote_map.start_page_favorites') },
          ]}
          onchange={(value) => onstartpage(value as StartPage)}
        />
        <SelectField
          label={t('remote_map.numpad_device')}
          hint={t('remote_map.numpad_device_hint')}
          value={numpadDevice}
          options={[
            { value: '', label: t('remote_map.numpad_device_keys') },
            ...devices.map((d) => ({ value: String(d.id), label: d.name })),
          ]}
          onchange={(value) => onnumpad('numpadDevice', value)}
        />
      {/if}
    </PadSection>
  {/if}

  {#if shown.gestures}
    <PadSection
      label={t('remote_map.gestures')}
      hint={t(gesturesMissing ? 'remote_map.gestures_missing' : 'remote_map.gestures_hint')}
      drawing={gesturesMissing ? null : GESTURE_PAD}
      {keys}
      {selected}
      {onselect}
      {pressed}
    />
  {/if}
</div>

<style>
  .keys {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    width: 100%;
    max-width: 360px;
    margin-inline: auto;
  }

  .headless {
    margin: 0;
    padding: var(--space-3);
    color: var(--text-variant);
    font-size: var(--size-caption);
    text-align: center;
  }
</style>

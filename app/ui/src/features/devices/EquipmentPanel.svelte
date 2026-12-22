<script lang="ts">
  import type { Device } from '../../lib/services/types';
  import { t } from '../../lib/i18n/index.svelte';
  import type { CommandSender } from './command-sender.svelte';
  import { holdRepeats } from '../remote/keys';
  import RemoteKey from '../remote/RemoteKey.svelte';
  import SendStatus from './SendStatus.svelte';
  import EquipmentArt from './EquipmentArt.svelte';
  import { stepsFor, volumeRank, type Control, type Panel } from './equipment-panel';
  import Icon from '../../lib/components/Icon.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import muteIcon from '@phosphor-icons/core/assets/regular/speaker-simple-slash.svg?raw';
  import minusIcon from '@phosphor-icons/core/assets/regular/minus.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import plugIcon from '@phosphor-icons/core/assets/regular/plugs.svg?raw';
  import tvIcon from '@phosphor-icons/core/assets/regular/television.svg?raw';
  import discIcon from '@phosphor-icons/core/assets/regular/disc.svg?raw';
  import gameIcon from '@phosphor-icons/core/assets/regular/game-controller.svg?raw';
  import radioIcon from '@phosphor-icons/core/assets/regular/radio.svg?raw';
  import btIcon from '@phosphor-icons/core/assets/regular/bluetooth.svg?raw';
  import screenIcon from '@phosphor-icons/core/assets/regular/monitor-play.svg?raw';
  import musicIcon from '@phosphor-icons/core/assets/regular/music-notes.svg?raw';
  import headphonesIcon from '@phosphor-icons/core/assets/regular/headphones.svg?raw';

  let {
    device,
    panel,
    sender,
    disabled,
  }: { device: Device; panel: Panel; sender: CommandSender; disabled: boolean } = $props();
  const uid = $props.id();
  const volume = $derived(panel.sections.find((s) => s.group === 'volume'));
  const sections = $derived(panel.sections.filter((s) => s !== volume));
  const model = $derived([device.manufacturer, device.model].filter(Boolean).join(' '));
  const icons = [minusIcon, muteIcon, plusIcon].map(phosphorPaths);
  const sources = [
    [/bluetooth/, btIcon],
    [/game|xbox|console|playstation/, gameIcon],
    [/sat|cbl|catv|tv/, tvIcon],
    [/bd|dvd|disc|cd|bluray/, discIcon],
    [/fm|am$|tuner|radio/, radioIcon],
    [/video|hdmi|media|stream/, screenIcon],
    [/phono|music/, musicIcon],
    [/audio/, headphonesIcon],
  ] as const;
  const inputs = sources.map(([re, icon]) => ({ re, paths: phosphorPaths(icon) }));
  const plug = phosphorPaths(plugIcon);
  const expanded = new Set([
    'sources',
    'sound',
    'levels',
    'picture',
    'disc',
    'presets',
    'game',
    'playback',
    'navigation',
  ]);
  let limits = $state<Record<string, number>>({});
  let preview = $state<string | null>(null);
  function key(c: Control, label = c.label) {
    return {
      label,
      binding: disabled ? null : { device, command: c.command },
      repeats: holdRepeats(c.command),
    };
  }
  function peek(text: string | null) {
    preview = text;
  }
  function volumeLabel(c: Control) {
    const rank = volumeRank(c.token);
    return rank === -1
      ? t('remote.key_volume_down')
      : rank === 1
        ? t('remote.key_volume_up')
        : c.token === 'mute'
          ? t('remote.key_mute')
          : c.label;
  }
</script>

<div class="panel-layout">
  <div class="console">
    <section class="face" aria-label={t('equipment.controls')}>
      <div class="unit">
        <div class="identity">
          <span class="kind">
            {t(
              panel.kind === 'other'
                ? 'equipment.generic'
                : panel.kind === 'disc'
                  ? 'equipment.disc_player'
                  : `equipment.${panel.kind}`,
            )}
          </span>
          <strong>{model || device.name}</strong>
        </div>
        <div class="art"><EquipmentArt kind={panel.kind} /></div>
      </div>
      {#if volume}
        <div class="volume" role="group" aria-label={t('equipment.volume')}>
          {#each volume.keys as c (c.slot)}
            <RemoteKey key={key(c, volumeLabel(c))} {sender} onpreview={peek}>
              <Icon paths={icons[volumeRank(c.token) + 1]} />
              {#if volumeRank(c.token) === 0}<span>{volumeLabel(c)}</span>{/if}
            </RemoteKey>
          {/each}
        </div>
      {/if}
    </section>
    <SendStatus {sender} {preview} />
  </div>
  <div class="sections">
    {#each sections as section, index (section.group + section.zone)}
      {@const id = section.group + section.zone}
      {@const parts = stepsFor(section)}
      {@const limit = limits[id] ?? 24}
      {@const label =
        section.group === 'zone'
          ? t('equipment.zone', { number: section.zone })
          : section.group === 'other'
            ? sections.length === 1
              ? t('devices.commands')
              : t('remote.more_keys')
            : t(`equipment.${section.group}`)}
      <details
        open={index === 0 ||
          expanded.has(section.group) ||
          section.group === 'zone' ||
          sections.length <= 3}
      >
        <summary id={uid + index}><span>{label}</span><small>{section.keys.length}</small></summary>
        {#if parts.pad.length}
          <div class="pad">
            {#each parts.pad as c, i (c.slot)}
              <RemoteKey
                key={key(c, i === 2 ? t('remote.key_select') : c.label)}
                {sender}
                onpreview={peek}
              >
                {#if i === 2}{t('remote.key_select')}{:else}
                  <svg aria-hidden="true" width="22" height="22" viewBox="0 0 24 24">
                    <path
                      d="m6 15 6-6 6 6"
                      transform={'rotate(' + [0, -90, 0, 90, 180][i] + ' 12 12)'}
                      fill="none"
                      stroke="currentColor"
                      stroke-linecap="round"
                      stroke-width="2"
                    />
                  </svg>
                {/if}
              </RemoteKey>
            {/each}
          </div>
        {/if}
        {#if parts.rows.length}
          <div class="levels">
            {#each parts.rows as pair (pair.up.slot)}
              <div class="pair">
                <RemoteKey key={key(pair.down)} {sender} onpreview={peek}>
                  <Icon paths={icons[0]} size={20} />
                </RemoteKey>
                <span>{pair.name}</span>
                <RemoteKey key={key(pair.up)} {sender} onpreview={peek}>
                  <Icon paths={icons[2]} size={20} />
                </RemoteKey>
              </div>
            {/each}
          </div>
        {/if}
        {#if parts.buttons.length}
          <div
            class="grid"
            class:sources={section.group === 'sources'}
            class:balanced={parts.buttons.length === 6}
            class:digits={section.group === 'digits'}
            role="group"
            aria-labelledby={uid + index}
          >
            {#each parts.buttons.slice(0, limit) as c (c.slot)}
              <RemoteKey key={key(c)} {sender} onpreview={peek}>
                {#if section.group === 'sources'}
                  <Icon
                    paths={inputs.find(({ re }) => re.test(c.token))?.paths ?? plug}
                    size={20}
                  />
                {/if}
                <span>{c.label}</span>
              </RemoteKey>
            {/each}
          </div>
          {#if parts.buttons.length > limit}
            <button type="button" class="expand" onclick={() => (limits[id] = limit + 24)}>
              {t('remote.more_keys')} (+{Math.min(24, parts.buttons.length - limit)})
            </button>
          {/if}
        {/if}
      </details>
    {/each}
  </div>
</div>

<style>
  .panel-layout {
    display: grid;
    gap: var(--space-4);
    align-items: start;
  }
  .console,
  .sections {
    min-width: 0;
  }
  .face {
    position: relative;
    isolation: isolate;
    overflow: hidden;
    border-radius: var(--radius-card);
    padding: clamp(16px, 4vw, 26px);
    background:
      radial-gradient(ellipse at 90% -10%, var(--equipment-bg-glow), transparent 68%),
      linear-gradient(130deg, var(--equipment-bg-start), var(--equipment-bg-end));
    color: var(--equipment-ink);
    box-shadow: var(--equipment-shadow);
  }
  .face::before {
    content: '';
    position: absolute;
    inset: 0;
    z-index: -1;
    background: repeating-linear-gradient(
      125deg,
      transparent 0 6px,
      var(--equipment-stripe) 6px 7px
    );
    mask-image: linear-gradient(90deg, transparent, currentColor);
  }
  .unit {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
  }
  .identity {
    min-width: 0;
    overflow-wrap: anywhere;
  }
  .kind {
    font-size: 0.72rem;
    font-weight: 600;
    letter-spacing: 0.1em;
    text-transform: uppercase;
    color: var(--equipment-kicker);
  }
  strong {
    display: block;
    margin-top: 6px;
    letter-spacing: -0.02em;
    font-size: clamp(1.08rem, 2.7vw, 1.5rem);
    line-height: 1.15;
    font-weight: 630;
  }
  .art {
    width: 46%;
    max-width: 240px;
    flex: none;
  }
  .volume {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(min(100%, 4.25rem), 1fr));
    gap: 8px;
    margin-top: 20px;
  }
  .volume :global(.remote-key) {
    padding-inline: 4px;
    min-height: 54px;
    background: var(--equipment-key-bg);
    border: 1px solid var(--equipment-key-border);
    color: var(--equipment-ink);
    font-size: 0.85rem;
    gap: 6px;
    flex-wrap: wrap;
  }
  .volume :global(.remote-key:hover:enabled) {
    background: var(--equipment-key-hover);
  }
  .volume :global(.remote-key.pressed:enabled) {
    background: var(--equipment-key-pressed-bg);
    color: var(--equipment-key-pressed-ink);
  }

  .console :global(.status) {
    margin: 10px 8px 0;
    overflow-wrap: anywhere;
  }
  /* In a single column, adding a preview above the hovered key would move
     the key out from under the pointer, alternating enter and leave. Reserve
     one line and keep the actual send result in flow, even if it wraps. */
  @media not all and (min-width: 768px) and (min-height: 480px) {
    .console :global(.status) {
      position: relative;
    }
    .console :global(.preview) {
      position: absolute;
      inset: 0;
      overflow: hidden;
      white-space: nowrap;
      text-overflow: ellipsis;
    }
    .console :global([role='status'].hidden) {
      position: static;
      white-space: normal;
      opacity: 0;
    }
  }
  .sections {
    display: grid;
    gap: 12px;
  }
  details {
    border-radius: var(--radius-card);
    background: var(--card);
    border: 1px solid var(--divider);
    min-width: 0;
  }
  summary {
    display: flex;
    align-items: center;
    gap: 10px;
    list-style: none;
    cursor: pointer;
    min-height: 56px;
    padding: 12px 18px;
    font-size: 1.04rem;
    font-weight: 620;
    letter-spacing: -0.01em;
    overflow-wrap: anywhere;
    border-radius: var(--radius-card);
  }
  summary::-webkit-details-marker {
    display: none;
  }
  summary:focus-visible {
    box-shadow: var(--focus-ring);
    outline: none;
  }
  small {
    margin-left: auto;
    font-size: 0.82rem;
    font-weight: 500;
    color: var(--text-variant);
  }
  summary::after {
    content: '';
    width: 7px;
    height: 7px;
    border: solid var(--text-variant);
    border-width: 0 1.6px 1.6px 0;
    transform: rotate(45deg);
    margin: 0 4px 4px;
    flex: none;
  }
  details[open] summary::after {
    transform: rotate(225deg);
    margin-bottom: -4px;
  }
  .pad {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 5px;
    margin: 0 auto 16px;
    max-width: 14rem;
    padding-inline: 10px;
  }
  .pad :global(button:first-child) {
    grid-column: 2;
  }
  .pad :global(button:nth-child(2)) {
    grid-column: 1;
  }
  .pad :global(button:nth-child(3)) {
    background: var(--primary);
    color: var(--on-primary);
  }
  .pad :global(button:last-child) {
    grid-column: 2;
  }
  .levels {
    display: grid;
    gap: 8px;
    padding: 0 14px 14px;
  }
  .pair {
    display: grid;
    grid-template-columns: 56px 1fr 56px;
    align-items: center;
    gap: 10px;
    text-align: center;
    font-weight: 550;
    font-size: 0.92rem;
    overflow-wrap: anywhere;
  }
  .expand {
    display: block;
    width: calc(100% - 28px);
    margin: 0 14px 14px;
    min-height: 48px;
    border: none;
    border-radius: var(--radius-key);
    background: var(--primary-container);
    color: var(--on-primary-container);
    font: inherit;
    cursor: pointer;
  }
  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(min(100%, 6.4rem), 1fr));
    gap: 8px;
    padding: 0 14px 14px;
  }
  .grid :global(.remote-key) {
    width: 100%;
    min-width: 0;
    min-height: 50px;
    font-size: 0.88rem;
    gap: 6px;
    padding: 10px;
    overflow-wrap: anywhere;
  }
  .sources {
    grid-template-columns: repeat(auto-fit, minmax(min(100%, 6rem), 1fr));
  }
  .sources :global(.remote-key) {
    padding: 8px 4px;
    flex-direction: column;
    background: var(--canvas);
    border: 1px solid var(--divider);
    min-height: 74px;
  }
  .sources :global(svg) {
    color: var(--primary);
  }
  .sources :global(.remote-key:hover:enabled) {
    border-color: var(--primary);
  }
  .sources :global(.remote-key.pressed:enabled) {
    background: var(--primary-container);
    color: var(--on-primary-container);
  }
  .balanced {
    grid-template-columns: repeat(auto-fit, minmax(min(100%, max(6rem, 30%)), 1fr));
  }
  .digits {
    grid-template-columns: repeat(3, minmax(0, 1fr));
  }
  .digits :global(button:nth-child(10):last-child) {
    grid-column: 2;
  }
  @media (min-width: 768px) and (min-height: 480px) {
    .panel-layout:has(details) {
      grid-template-columns: minmax(0, 0.84fr) minmax(0, 1.45fr);
    }
    .panel-layout:has(details) .unit {
      flex-direction: column;
      align-items: start;
      gap: 22px;
    }
    .panel-layout:has(details) .art {
      width: 100%;
      margin: 0 auto;
    }
    .face {
      padding: clamp(16px, 2.2vw, 26px);
    }
    .console {
      position: sticky;
      top: 20px;
    }
  }
  @media (min-width: 768px) and (max-width: 960px) {
    .volume {
      grid-template-columns: repeat(auto-fit, minmax(min(100%, 3rem), 1fr));
    }
  }
</style>

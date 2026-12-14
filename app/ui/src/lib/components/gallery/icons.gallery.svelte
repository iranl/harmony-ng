<script lang="ts">
  import { phosphorPaths, type IconWeights } from '../../icons/phosphor';
  import { remoteIcon } from '../../icons/remote';
  import Icon from '../Icon.svelte';

  interface Candidate {
    /** Phosphor name, without the weight suffix. */
    readonly name: string;
    /** What the app would use it for. */
    readonly use: string;
    /** Drawn for the app, when Phosphor has none. */
    readonly drawn?: IconWeights;
  }

  interface Group {
    readonly title: string;
    readonly icons: readonly Candidate[];
    /** What Phosphor has no icon for in this group. */
    readonly missing?: string;
  }

  // The icons the app needs (discussion #433): coverage, regular and fill, at 24 and 20 px
  const groups: readonly Group[] = [
    {
      title: 'Tabs',
      icons: [
        { name: 'remote', use: 'Remote (drawn for the app)', drawn: remoteIcon },
        { name: 'device-mobile', use: 'Phosphor, next to it' },
        { name: 'play-circle', use: 'Activities' },
        { name: 'squares-four', use: 'Activities (other)' },
        { name: 'television', use: 'Devices' },
        { name: 'devices', use: 'Devices (other)' },
        { name: 'gear-six', use: 'Settings' },
        { name: 'gear', use: 'Settings (other)' },
      ],
      missing: 'no remote control: src/lib/icons/remote.ts draws one on the same grid',
    },
    {
      title: 'TV and inputs',
      icons: [
        { name: 'television', use: 'TV' },
        { name: 'television-simple', use: 'TV input' },
        { name: 'plugs', use: 'HDMI' },
        { name: 'usb', use: 'USB' },
        { name: 'video', use: 'AV' },
        { name: 'sign-in', use: 'Input' },
        { name: 'arrows-left-right', use: 'Switch input' },
      ],
      missing: 'no HDMI, AV or input connector: plugs, video and sign-in stand in',
    },
    {
      title: 'Power',
      icons: [
        { name: 'power', use: 'Power on, off and toggle' },
        { name: 'toggle-left', use: 'Off' },
        { name: 'toggle-right', use: 'On' },
      ],
      missing: 'one power symbol only: on, off and toggle need a label or a colour',
    },
    {
      title: 'Volume and channel',
      icons: [
        { name: 'speaker-high', use: 'Volume up' },
        { name: 'speaker-low', use: 'Volume down' },
        { name: 'speaker-none', use: 'Volume' },
        { name: 'speaker-slash', use: 'Mute' },
        { name: 'speaker-x', use: 'Muted' },
        { name: 'plus', use: 'Channel up' },
        { name: 'minus', use: 'Channel down' },
      ],
    },
    {
      title: 'Media keys',
      icons: [
        { name: 'play', use: 'Play' },
        { name: 'pause', use: 'Pause' },
        { name: 'play-pause', use: 'Play/pause' },
        { name: 'stop', use: 'Stop' },
        { name: 'rewind', use: 'Rewind' },
        { name: 'fast-forward', use: 'Fast forward' },
        { name: 'skip-back', use: 'Previous' },
        { name: 'skip-forward', use: 'Next' },
        { name: 'record', use: 'Record' },
      ],
    },
    {
      title: 'Navigation keys',
      icons: [
        { name: 'caret-up', use: 'Up' },
        { name: 'caret-down', use: 'Down' },
        { name: 'caret-left', use: 'Left' },
        { name: 'caret-right', use: 'Right' },
        { name: 'arrow-u-up-left', use: 'Back' },
        { name: 'house', use: 'Home' },
        { name: 'list', use: 'Menu' },
        { name: 'info', use: 'Info' },
        { name: 'dots-three', use: 'More' },
      ],
    },
    {
      title: 'Connections, Hub and settings',
      icons: [
        { name: 'bluetooth', use: 'Bluetooth' },
        { name: 'bluetooth-connected', use: 'Bluetooth connected' },
        { name: 'bluetooth-slash', use: 'Bluetooth off' },
        { name: 'wifi-high', use: 'Wi-Fi' },
        { name: 'wifi-slash', use: 'Wi-Fi off' },
        { name: 'broadcast', use: 'Hub' },
        { name: 'cpu', use: 'Hub (other)' },
        { name: 'gear', use: 'Settings' },
        { name: 'sliders-horizontal', use: 'Adjust' },
      ],
      missing: 'no Hub or remote device: broadcast or cpu stands in',
    },
  ];

  // The icons used in a button, side by side at 20 and 24 px for the sharpness check
  const buttonIcons = ['power', 'play', 'pause', 'speaker-high', 'speaker-slash', 'plus', 'house'];

  const weights = ['regular', 'fill'] as const;
  type Weight = (typeof weights)[number];

  // Lazy: only the icons listed above are loaded. The gallery is not in the production bundle.
  const sources: Record<Weight, Record<string, () => Promise<string>>> = {
    regular: import.meta.glob<string>('/node_modules/@phosphor-icons/core/assets/regular/*.svg', {
      query: '?raw',
      import: 'default',
    }),
    fill: import.meta.glob<string>('/node_modules/@phosphor-icons/core/assets/fill/*.svg', {
      query: '?raw',
      import: 'default',
    }),
  };

  function sourceKey(name: string, weight: Weight): string {
    const file = weight === 'regular' ? name : `${name}-fill`;
    return `/node_modules/@phosphor-icons/core/assets/${weight}/${file}.svg`;
  }

  const names = [
    ...new Set([
      ...groups.flatMap((g) => g.icons.filter((i) => !i.drawn).map((i) => i.name)),
      ...buttonIcons,
    ]),
  ];

  let paths = $state<Record<string, readonly string[]>>({});
  let unknown = $state<readonly string[]>([]);

  $effect(() => {
    let cancelled = false;
    const keys = names.flatMap((name) => weights.map((weight) => ({ name, weight })));
    const absent = keys.filter(({ name, weight }) => !(sourceKey(name, weight) in sources[weight]));
    void Promise.all(
      keys
        .filter((key) => !absent.includes(key))
        .map(async ({ name, weight }) => {
          const svg = await sources[weight][sourceKey(name, weight)]();
          return [`${weight}:${name}`, phosphorPaths(svg)] as const;
        }),
    ).then((loaded) => {
      if (cancelled) return;
      paths = Object.fromEntries(loaded);
      unknown = absent.map(({ name, weight }) => `${name} (${weight})`);
    });
    return () => {
      cancelled = true;
    };
  });
</script>

<div class="icons">
  <p class="icons__note">
    Phosphor 2.1.1, as the remote themes. Each row: regular and fill at 24 px (rows and bars), then
    at 20 px (buttons).
  </p>
  {#if unknown.length > 0}
    <p class="icons__note" role="alert">Not in Phosphor: {unknown.join(', ')}</p>
  {/if}

  {#each groups as group (group.title)}
    <section class="icons__group">
      <h3 class="icons__title">{group.title}</h3>
      {#if group.missing}
        <p class="icons__note">Missing: {group.missing}.</p>
      {/if}
      <div class="icons__grid">
        {#each group.icons as icon (icon.name + icon.use)}
          <div class="icons__row">
            <span class="icons__cells">
              {#each [24, 20] as const as size (size)}
                {#each weights as weight (weight)}
                  <span class="icons__cell">
                    <Icon
                      paths={icon.drawn?.[weight] ?? paths[`${weight}:${icon.name}`] ?? []}
                      {size}
                    />
                  </span>
                {/each}
              {/each}
            </span>
            <span class="icons__label">
              <span>{icon.use}</span>
              <code>{icon.name}</code>
            </span>
          </div>
        {/each}
      </div>
    </section>
  {/each}

  <section class="icons__group" data-testid="icon-sizes">
    <h3 class="icons__title">Button icons, 20 px and 24 px</h3>
    {#each [20, 24] as const as size (size)}
      <div class="icons__buttons">
        <span class="icons__size">{size} px</span>
        {#each buttonIcons as name (name)}
          <span class="icons__button">
            <Icon paths={paths[`regular:${name}`] ?? []} {size} />
          </span>
        {/each}
      </div>
    {/each}
  </section>
</div>

<style>
  .icons {
    display: flex;
    flex-direction: column;
    gap: var(--space-6);
    color: var(--text);
    font-family: var(--font-sans);
  }

  .icons__group {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .icons__title {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    font-weight: 500;
  }

  .icons__note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .icons__grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(280px, 1fr));
    gap: var(--space-2) var(--space-5);
  }

  .icons__row {
    display: flex;
    align-items: center;
    gap: var(--space-4);
  }

  .icons__cells {
    display: flex;
    gap: var(--space-2);
  }

  .icons__cell {
    display: inline-grid;
    place-items: center;
    width: 32px;
    height: 32px;
  }

  .icons__label {
    display: flex;
    flex-direction: column;
    font-size: var(--size-body);
  }

  .icons__label code {
    color: var(--text-variant);
    font-size: 0.8em;
  }

  .icons__buttons {
    display: flex;
    align-items: center;
    gap: var(--space-3);
  }

  .icons__size {
    width: 48px;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .icons__button {
    display: inline-grid;
    place-items: center;
    width: var(--touch-min);
    height: var(--touch-min);
    border-radius: var(--radius-full);
    background: var(--key);
  }
</style>

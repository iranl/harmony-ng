<script lang="ts" module>
  import type { BindingSource } from './binding-source';

  /** What the picture shows of one key. */
  export interface KeyState {
    /** The key's accessible name: its name and what it does. */
    label: string;
    source: BindingSource;
    /** It does something in the page's context. */
    bound: boolean;
    /** It has a long or double press. */
    multi: boolean;
    /** Physical navigation takes it: it cannot be bound. */
    reserved: boolean;
  }
</script>

<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { Glyph, KeyShape, RemoteDrawing } from './remote-drawings';

  /**
   * A remote drawn with its keys (docs/UI_INVENTORY.md 11.3.06 to 11.3.09): each key is a button
   * that selects it, marked by where its binding comes from. A touch remote's screen holds the
   * `screen` content. `pressed` lights the key that is down on the physical remote now.
   */
  interface Props {
    drawing: RemoteDrawing;
    /** The group's accessible name. */
    label: string;
    keys: (id: string) => KeyState;
    selected: string | null;
    onselect: (id: string) => void;
    /** The key held down on the physical remote, from the Hub's button events. */
    pressed?: string | null;
    screen?: Snippet;
  }

  let { drawing, label, keys, selected, onselect, pressed = null, screen }: Props = $props();

  const [vx, vy, vw, vh] = $derived(drawing.view);
  const [bx, by, bw, bh, br] = $derived(drawing.body);
  /** The screen's place in the picture, in percent, for the HTML laid over it. */
  const screenBox = $derived.by(() => {
    if (!drawing.screen) return null;
    const [x, y, w, h] = drawing.screen;
    const percent = (value: number, total: number) => `${(value / total) * 100}%`;
    return `left:${percent(x - vx, vw)};top:${percent(y - vy, vh)};width:${percent(w, vw)};height:${percent(h, vh)}`;
  });

  function centre(key: KeyShape): readonly [number, number] {
    if (key.at) return key.at;
    if (key.circle) return [key.circle[0], key.circle[1]];
    const [x, y, w, h] = key.rect!;
    return [x + w / 2, y + h / 2];
  }

  /** The name holds the text drawn on the key (WCAG 2.5.3): "Vol +" is not in "Volume up". */
  function nameOf(key: KeyShape, { label }: KeyState): string {
    const drawn = !key.colour && !key.glyph && key.text;
    if (!drawn || !/\p{L}/u.test(drawn)) return label;
    return label.toLowerCase().includes(drawn.toLowerCase()) ? label : `${label} · ${drawn}`;
  }

  function onkeydown(event: KeyboardEvent, id: string): void {
    if (event.key !== 'Enter' && event.key !== ' ') return;
    event.preventDefault();
    onselect(id);
  }
</script>

{#snippet glyph(name: Glyph)}
  {#if name === 'play'}
    <polygon points="-9,-11 13,0 -9,11" />
  {:else if name === 'pause'}
    <rect x="-9" y="-11" width="6" height="22" /><rect x="3" y="-11" width="6" height="22" />
  {:else if name === 'stop'}
    <rect x="-10" y="-10" width="20" height="20" rx="2" />
  {:else if name === 'rec'}
    <circle r="11" class="rec" />
  {:else if name === 'rew'}
    <rect x="-24" y="-10" width="4" height="20" /><polygon points="2,-10 -18,0 2,10" />
    <polygon points="20,-10 0,0 20,10" />
  {:else if name === 'ff'}
    <polygon points="-20,-10 0,0 -20,10" /><polygon points="-2,-10 18,0 -2,10" />
    <rect x="20" y="-10" width="4" height="20" />
  {:else if name === 'prev'}
    <rect x="-14" y="-10" width="4" height="20" /><polygon points="12,-10 -8,0 12,10" />
  {:else if name === 'next'}
    <polygon points="-12,-10 8,0 -12,10" /><rect x="10" y="-10" width="4" height="20" />
  {:else if name === 'playpause'}
    <polygon points="-18,-10 0,0 -18,10" /><rect x="4" y="-10" width="5" height="20" />
    <rect x="13" y="-10" width="5" height="20" />
  {:else if name === 'up'}
    <polygon points="-12,7 12,7 0,-8" />
  {:else if name === 'down'}
    <polygon points="-12,-7 12,-7 0,8" />
  {:else if name === 'left'}
    <polygon points="7,-12 7,12 -8,0" />
  {:else if name === 'right'}
    <polygon points="-7,-12 -7,12 8,0" />
  {:else if name === 'tap'}
    <circle r="10" />
  {:else if name === 'mute'}
    <polygon points="-16,-6 -8,-6 2,-15 2,15 -8,6 -16,6" />
    <line x1="8" y1="-9" x2="22" y2="9" class="line" /><line
      x1="22"
      y1="-9"
      x2="8"
      y2="9"
      class="line"
    />
  {:else if name === 'back'}
    <path d="M -14 -2 H 10 A 9 9 0 0 1 10 16 H -2" class="line" />
    <polygon points="-20,-2 -10,-11 -10,7" />
  {:else if name === 'bulb'}
    <circle cy="-6" r="11" class="line" /><rect x="-6" y="7" width="12" height="9" rx="2" />
  {:else if name === 'plug'}
    <rect x="-14" y="-14" width="28" height="28" rx="8" class="line" />
    <rect x="-7" y="-7" width="4" height="9" /><rect x="3" y="-7" width="4" height="9" />
  {/if}
{/snippet}

<div class="picture" style:aspect-ratio="{vw} / {vh}">
  <svg viewBox="{vx} {vy} {vw} {vh}" role="group" aria-label={label}>
    <rect class="body" x={bx} y={by} width={bw} height={bh} rx={br} />
    {#if drawing.screen}
      {@const [sx, sy, sw, sh] = drawing.screen}
      <rect class="screen" x={sx - 4} y={sy - 4} width={sw + 8} height={sh + 8} rx="6" />
    {/if}
    {#each drawing.screenKeys ?? [] as [x, y, w, h], index (index)}
      <rect class="screen-key" {x} {y} width={w} height={h} rx="4" />
    {/each}
    {#each drawing.keys as key (key.id)}
      {@const state = keys(key.id)}
      {@const [cx, cy] = centre(key)}
      <g
        class="key {state.source}"
        class:bound={state.bound}
        class:reserved={state.reserved}
        class:selected={selected === key.id}
        class:pressed={pressed === key.id}
        role="button"
        tabindex="0"
        aria-label={nameOf(key, state)}
        aria-pressed={selected === key.id}
        aria-disabled={state.reserved || undefined}
        data-key={key.id}
        onclick={() => onselect(key.id)}
        onkeydown={(event) => onkeydown(event, key.id)}
      >
        {#if key.circle}
          <circle cx={key.circle[0]} cy={key.circle[1]} r={key.circle[2]} />
        {:else if key.poly}
          <polygon points={key.poly.map((point) => point.join(',')).join(' ')} />
        {:else}
          {@const [x, y, w, h, r] = key.rect!}
          <rect {x} {y} width={w} height={h} rx={r} />
        {/if}
        {#if key.colour}
          <rect class="bar {key.colour}" x={cx - 26} y={cy - 6} width="52" height="12" rx="6" />
        {:else if key.glyph}
          <g class="glyph" transform="translate({cx} {cy})">{@render glyph(key.glyph)}</g>
        {:else}
          <text x={cx} y={cy} font-size={key.size ?? 20}>{key.text}</text>
        {/if}
        {#if state.multi}
          <circle class="multi" cx={cx + 22} cy={cy - 16} r="6" />
        {/if}
      </g>
    {/each}
  </svg>
  {#if screen && screenBox}
    <div class="screen-content" style={screenBox}>{@render screen()}</div>
  {/if}
</div>

<style>
  .picture {
    position: relative;
    width: 100%;
  }

  svg {
    display: block;
    width: 100%;
    height: 100%;
  }

  .body {
    fill: var(--card);
    stroke: var(--divider);
    stroke-width: 4;
  }

  .screen {
    fill: var(--canvas);
  }

  .screen-key {
    fill: none;
    stroke: var(--divider);
    stroke-width: 2;
  }

  .key {
    cursor: pointer;
    outline: none;
  }

  .key > :is(rect, circle, polygon):first-child {
    fill: var(--key);
    stroke: var(--outline);
    stroke-width: 3;
    stroke-linejoin: round;
    transition: fill var(--dur-short) var(--ease-standard);
  }

  /* Bound here: filled. Inherited (the defaults, the command of the same name): dashed. */
  .key.bound.here > :first-child {
    fill: var(--primary-container);
    stroke: var(--primary);
  }

  .key.bound:is(.default, .name) > :first-child {
    stroke: var(--primary);
    stroke-dasharray: 10 8;
  }

  .key.fixed > :first-child {
    stroke: var(--text-variant);
  }

  .key.reserved {
    cursor: not-allowed;
    opacity: 0.45;
  }

  .key.selected > :first-child {
    stroke: var(--primary);
    stroke-width: 7;
  }

  /* Down on the physical remote now: lit, whatever the key's binding (the class twice, to weigh
     as much as `.key.bound.here`). */
  .key.pressed.pressed > :first-child {
    fill: var(--primary);
    stroke: var(--primary);
    transition: none;
  }

  /* The focus ring is drawn apart from the selection: focus can be on another key. */
  .key:focus-visible {
    outline: 3px solid var(--text);
    outline-offset: 3px;
  }

  text,
  .glyph {
    fill: var(--text);
    pointer-events: none;
  }

  text {
    text-anchor: middle;
    dominant-baseline: central;
    font-weight: 600;
  }

  .glyph .line {
    fill: none;
    stroke: var(--text);
    stroke-width: 4;
    stroke-linecap: round;
  }

  .glyph .rec {
    fill: var(--key-red);
  }

  .bar {
    pointer-events: none;
  }

  .bar.red {
    fill: var(--key-red);
  }

  .bar.green {
    fill: var(--key-green);
  }

  .bar.yellow {
    fill: var(--key-yellow);
  }

  .bar.blue {
    fill: var(--key-blue);
  }

  .multi {
    fill: var(--primary);
    pointer-events: none;
  }

  .key.pressed :is(text, .glyph, .multi) {
    fill: var(--on-primary);
  }

  .key.pressed .glyph .line {
    fill: none;
    stroke: var(--on-primary);
  }

  @media (forced-colors: active) {
    /* Forced colours drop the fill that marks a key bound here: a thicker outline marks it. */
    .key.bound.here > :first-child {
      stroke-width: 7;
    }

    .key.selected > :first-child {
      stroke-width: 11;
    }

    .key.pressed.pressed > :first-child {
      fill: Highlight;
      stroke: Highlight;
    }

    .key.pressed :is(text, .glyph, .multi) {
      fill: HighlightText;
    }

    .key.pressed .glyph .line {
      fill: none;
      stroke: HighlightText;
    }
  }

  .screen-content {
    position: absolute;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    overflow: hidden;
  }
</style>

<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import { activityIconName, ICON_CHOICES, iconChoice } from './icons';

  /**
   * The activity icons as one choice (radio buttons drawn as tiles), each drawn as the remotes
   * will draw it for this activity. A stored icon the app does not list (an older stock image)
   * stays selectable as "Current icon".
   */
  interface Props {
    /** Accessible name of the group. */
    label: string;
    value: string;
    /** The activity's name and type, which the remotes fall back to (Custom, an unknown icon). */
    activity: { name: string; type?: string };
    onchange: (key: string) => void;
  }

  let { label, value, activity, onchange }: Props = $props();

  const name = $props.id();
  const known = $derived(iconChoice(value) !== undefined);
  const choices = $derived(known ? ICON_CHOICES : [value, ...ICON_CHOICES]);

  // A choice stored without `.png` is the same choice as the file name.
  const isChosen = (key: string): boolean => (iconChoice(value) ?? value) === key;
  const iconLabel = (key: string): string =>
    known || key !== value ? activityIconName(key) : t('activity_icons.current');
</script>

<div class="grid" role="radiogroup" aria-label={label}>
  {#each choices as key (key)}
    <label class="tile" class:selected={isChosen(key)}>
      <input
        class="radio"
        type="radio"
        {name}
        value={key}
        checked={isChosen(key)}
        onchange={() => onchange(key)}
      />
      <Icon paths={activityIconPaths({ ...activity, icon: key })} />
      <span class="name">{iconLabel(key)}</span>
    </label>
  {/each}
</div>

<style>
  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(96px, 1fr));
    gap: var(--space-2);
  }

  .tile {
    position: relative;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-1);
    min-height: 80px;
    padding: var(--space-2);
    border: 1px solid var(--divider);
    border-radius: var(--radius-chip);
    background: var(--key);
    color: var(--text);
    text-align: center;
    cursor: pointer;
  }

  .tile.selected {
    border-color: var(--primary);
    background: var(--primary-container);
    color: var(--on-primary-container);
  }

  .tile:focus-within {
    box-shadow: var(--focus-ring);
  }

  /* Kept in the accessibility tree and the tab order; the tile shows its state. */
  .radio {
    position: absolute;
    opacity: 0;
    pointer-events: none;
  }

  .name {
    font-size: var(--size-caption);
    line-height: 1.2;
    overflow-wrap: anywhere;
  }
</style>

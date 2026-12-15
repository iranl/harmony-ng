<script lang="ts">
  import IconChoiceGrid from '../../lib/components/IconChoiceGrid.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import { activityIconName, ICON_CHOICES, iconChoice } from './icons';

  /**
   * The activity icons as one choice, each drawn as the remotes will draw it for this activity. A
   * stored icon the app does not list (an older stock image) stays selectable as "Current icon".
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

  const known = $derived(iconChoice(value) !== undefined);
  const choices = $derived(
    (known ? ICON_CHOICES : [value, ...ICON_CHOICES]).map((key) => ({
      key,
      label: known || key !== value ? activityIconName(key) : t('activity_icons.current'),
      paths: activityIconPaths({ ...activity, icon: key }),
    })),
  );
</script>

<!-- A choice stored without `.png` is the same choice as the file name. -->
<IconChoiceGrid {label} {choices} value={iconChoice(value) ?? value} {onchange} />

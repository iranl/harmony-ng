<script lang="ts">
  import IconChoiceGrid from '../../lib/components/IconChoiceGrid.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconChoices, ICON_CHOICES, iconChoice, type IconActivity } from './icons';

  /**
   * The activity icons as one choice, each drawn as the remotes will draw it for this activity. A
   * stored icon the app does not list (an older stock image) stays selectable as "Current icon".
   */
  interface Props {
    /** Accessible name of the group. */
    label: string;
    value: string;
    activity: IconActivity;
    onchange: (key: string) => void;
  }

  let { label, value, activity, onchange }: Props = $props();

  const known = $derived(iconChoice(value) !== undefined);
  const choices = $derived(
    activityIconChoices(activity, known ? ICON_CHOICES : [value, ...ICON_CHOICES]).map((choice) =>
      known || choice.key !== value ? choice : { ...choice, label: t('activity_icons.current') },
    ),
  );
</script>

<!-- A choice stored without `.png` is the same choice as the file name. -->
<IconChoiceGrid {label} {choices} value={iconChoice(value) ?? value} {onchange} />

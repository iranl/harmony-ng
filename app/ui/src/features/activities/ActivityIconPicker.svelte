<script lang="ts">
  import IconPicker, { type IconPickerHttp } from '../../lib/components/IconPicker.svelte';
  import type { SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import { activityIconChoices, drawActivityIcon, iconChoice, type IconActivity } from './icons';

  /**
   * The full icon picker for an activity (docs/UI_INVENTORY.md 6.06, 6.08): its 28 icons first,
   * drawn as the remotes draw this activity, then every icon of the Hub and of the stock set.
   */
  interface Props {
    label: string;
    value: string;
    activity: IconActivity;
    onchange: (key: string) => void;
    http?: IconPickerHttp;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let { label, value, activity, onchange, http, snackbar }: Props = $props();
</script>

<!-- A choice stored without `.png` is the same choice as the file name. -->
<IconPicker
  {label}
  choices={activityIconChoices(activity)}
  choicesCategory="activities"
  value={iconChoice(value) ?? value}
  draw={drawActivityIcon(activity)}
  {onchange}
  {http}
  {snackbar}
/>

<script lang="ts">
  import Dialog from '../../lib/components/Dialog.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';

  interface Props {
    onclosesheet: () => void;
    oncanceldialog: () => void;
  }

  let { onclosesheet, oncanceldialog }: Props = $props();
  let dialogOpen = $state(false);
</script>

<Sheet open title="Device" closeLabel="Close" onclose={onclosesheet}>
  <button type="button" onclick={() => (dialogOpen = true)}>Delete device</button>
</Sheet>

<!-- Rendered beside the sheet, not inside it: two traps are active at once. -->
<Dialog
  open={dialogOpen}
  destructive
  title="Delete the device?"
  confirmLabel="Delete"
  cancelLabel="Cancel"
  onconfirm={() => (dialogOpen = false)}
  oncancel={() => {
    dialogOpen = false;
    oncanceldialog();
  }}
/>

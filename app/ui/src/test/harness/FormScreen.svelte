<script lang="ts">
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { guardUnsavedChanges } from '../../lib/router/router.svelte';

  // A one-field form: it has unsaved changes once the field holds text.
  let name = $state('');
  guardUnsavedChanges(() => name !== '');
</script>

<ScreenTitle title="Form" />
<label>Name <input bind:value={name} /></label>

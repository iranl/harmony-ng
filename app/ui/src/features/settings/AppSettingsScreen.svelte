<script lang="ts">
  import SelectField from '../../lib/components/SelectField.svelte';
  import { initRemoteLayout, isRemoteLayout } from '../../lib/design/remote-layout.svelte';
  import { t } from '../../lib/i18n/index.svelte';

  const layout = initRemoteLayout();
</script>

<SelectField
  label={t('remote.control_layout')}
  value={layout.preference}
  options={[
    { value: 'standard', label: t('remote.layout_standard') },
    { value: 'split', label: t('remote.layout_split') },
  ]}
  onchange={(value) => {
    if (isRemoteLayout(value)) layout.setPreference(value);
  }}
/>

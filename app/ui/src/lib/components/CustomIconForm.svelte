<script lang="ts">
  import { t } from '../i18n/index.svelte';
  import {
    CUSTOM_ICON_MAX_BYTES,
    customIconFile,
    customIconName,
    decodeImage,
    resizeIcon,
    suggestedIconName,
    suggestsInvert,
  } from '../icons/custom-icon';
  import { iconFileKey } from '../icons/icon-catalog';
  import { HubError, type HubHttpClient } from '../services/http';
  import { fetchIconImage, uploadCustomIcon } from '../services/icons';
  import { errorMessage } from '../util/errors';
  import Button from './Button.svelte';
  import Dialog from './Dialog.svelte';
  import SwitchRow from './SwitchRow.svelte';
  import TextField from './TextField.svelte';

  /**
   * A custom icon (docs/UI_INVENTORY.md 18.04): an image from an address (downloaded by the Hub,
   * only when asked) or from a file, resized in the page, maybe made a white silhouette, then
   * uploaded. The remotes draw it once an activity or a device using it is pushed to them.
   */
  interface Props {
    http: Pick<HubHttpClient, 'getBlob' | 'post'>;
    /**
     * The uploaded icons' file names: an upload with one of their names replaces it. `null` when
     * the Hub's list could not be read: every upload then asks first.
     */
    uploaded: readonly string[] | null;
    /** Called with the stored file name once the Hub has it. */
    onuploaded: (filename: string) => void;
  }

  let { http, uploaded, onuploaded }: Props = $props();

  let address = $state('');
  let image = $state.raw<HTMLImageElement | null>(null);
  let name = $state('');
  let invert = $state(false);
  let fetching = $state(false);
  let uploading = $state(false);
  let confirming = $state(false);
  let problem = $state('');
  let fileInput = $state<HTMLInputElement>();
  /** Counts the images asked for: only the last one asked for is shown. */
  let loads = 0;

  const cleanName = $derived(customIconName(name));
  const file = $derived(customIconFile(cleanName));
  const taken = $derived(
    cleanName !== '' &&
      (uploaded === null || uploaded.some((each) => iconFileKey(each) === iconFileKey(file))),
  );
  const takenHint = $derived(
    uploaded === null ? t('icon_picker.name_unchecked') : t('icon_picker.name_taken'),
  );
  const preview = $derived(image && resizeIcon(image, invert));
  const tooLarge = $derived(preview !== null && preview.bytes > CUSTOM_ICON_MAX_BYTES);
  const validAddress = $derived(/^https?:\/\/\S+$/i.test(address.trim()));

  async function show(load: () => Promise<Blob>, source: string): Promise<void> {
    const run = ++loads;
    problem = '';
    try {
      const next = await decodeImage(await load());
      if (run !== loads) return;
      image = next;
      invert = suggestsInvert(next);
      name = suggestedIconName(source) || name;
    } catch (error) {
      if (run !== loads) return;
      problem =
        error instanceof HubError
          ? t('icon_picker.fetch_failed', { error: errorMessage(error) })
          : t('icon_picker.not_image');
    }
  }

  async function fetchAddress(): Promise<void> {
    const url = address.trim();
    fetching = true;
    try {
      await show(() => fetchIconImage(http, url), url);
    } finally {
      fetching = false;
    }
  }

  function chooseFile(event: Event & { currentTarget: HTMLInputElement }): void {
    const picked = event.currentTarget.files?.[0];
    event.currentTarget.value = '';
    if (picked) void show(() => Promise.resolve(picked), picked.name);
  }

  async function upload(): Promise<void> {
    confirming = false;
    if (!preview || !cleanName) return;
    uploading = true;
    problem = '';
    try {
      const stored = await uploadCustomIcon(http, cleanName, preview.base64);
      // An image still loading would fill the emptied form again.
      loads++;
      image = null;
      address = '';
      name = '';
      onuploaded(stored.filename || file);
    } catch (error) {
      problem = t('icon_picker.upload_failed', { error: errorMessage(error) });
    } finally {
      uploading = false;
    }
  }
</script>

<div class="form">
  <div class="source">
    <TextField
      label={t('icon_picker.address')}
      type="url"
      inputmode="url"
      autocomplete="off"
      hint={t('icon_picker.address_hint')}
      bind:value={address}
    />
    <div class="actions">
      <Button
        variant="tonal"
        disabled={!validAddress || fetching}
        loading={fetching}
        onclick={fetchAddress}
      >
        {t('icon_picker.fetch')}
      </Button>
      <Button variant="outlined" onclick={() => fileInput?.click()}>
        {t('icon_picker.choose_file')}
      </Button>
      <input
        class="file"
        type="file"
        accept="image/*"
        tabindex="-1"
        aria-hidden="true"
        bind:this={fileInput}
        onchange={chooseFile}
      />
    </div>
  </div>

  {#if preview}
    <div class="preview">
      <span class="frame"><img src={preview.dataUrl} alt={t('icon_picker.preview')} /></span>
      <p class="size">
        {t('icon_picker.preview_size', { size: preview.size, bytes: preview.bytes })}
      </p>
    </div>
    <SwitchRow
      label={t('icon_picker.invert')}
      description={t('icon_picker.invert_help')}
      bind:checked={invert}
    />
    <TextField
      label={t('icon_picker.name')}
      autocomplete="off"
      hint={taken ? takenHint : undefined}
      bind:value={name}
    />
    <div>
      <Button
        disabled={!cleanName || tooLarge || uploading}
        loading={uploading}
        onclick={() => (taken ? (confirming = true) : upload())}
      >
        {t('icon_picker.upload')}
      </Button>
    </div>
  {/if}

  {#if tooLarge}<p class="problem" role="alert">{t('icon_picker.too_large')}</p>{/if}
  {#if problem}<p class="problem" role="alert">{problem}</p>{/if}
</div>

<Dialog
  open={confirming}
  title={t('icon_picker.replace_title', { name: file })}
  message={uploaded === null ? t('icon_picker.name_unchecked') : undefined}
  confirmLabel={t('icon_picker.replace')}
  cancelLabel={t('actions.cancel')}
  onconfirm={upload}
  oncancel={() => (confirming = false)}
/>

<style>
  .form,
  .source {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .file {
    display: none;
  }

  .preview {
    display: flex;
    align-items: center;
    gap: var(--space-3);
  }

  /* The remote's dark screen, where the icon will be shown. */
  .frame {
    display: grid;
    place-items: center;
    width: 72px;
    height: 72px;
    border-radius: var(--radius-chip);
    background: var(--nav);
  }

  :global([data-theme='light']) .frame {
    background: var(--inverse);
  }

  .size,
  .problem {
    margin: 0;
    font-size: var(--size-label);
    color: var(--text-variant);
  }

  .problem {
    color: var(--error);
  }
</style>

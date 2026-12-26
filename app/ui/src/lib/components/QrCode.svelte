<script lang="ts">
  import { qrMatrix } from '../util/qr';

  /** A text as a QR code to scan with a phone. Shows nothing for a text that is too long. */
  interface Props {
    text: string;
    label: string;
  }

  let { text, label }: Props = $props();

  const rows = $derived(qrMatrix(text));
  /** The light border scanners need, in modules. */
  const border = 4;
  const size = $derived((rows?.length ?? 0) + 2 * border);
  const path = $derived(
    (rows ?? [])
      .flatMap((row, y) =>
        row.map((dark, x) => (dark ? `M${x + border} ${y + border}h1v1h-1z` : '')),
      )
      .join(''),
  );
</script>

{#if rows}
  <svg viewBox="0 0 {size} {size}" role="img" aria-label={label} shape-rendering="crispEdges">
    <rect width={size} height={size} fill="#fff" />
    <path d={path} fill="#000" />
  </svg>
{/if}

<style>
  /* Black on white in the dark theme too: many scanners do not read a light code on dark. */
  svg {
    display: block;
    width: min(100%, 15rem);
    margin-inline: auto;
    border-radius: var(--radius-key);
  }
</style>

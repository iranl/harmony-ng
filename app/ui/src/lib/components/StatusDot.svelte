<script lang="ts">
  export type StatusTone = 'live' | 'attention' | 'inactive';

  interface Props {
    label: string;
    tone?: StatusTone;
  }

  let { label, tone = 'inactive' }: Props = $props();
</script>

<span class="status-dot" data-tone={tone}>
  <span class="dot" aria-hidden="true"></span>
  <span class="word">{label}</span>
</span>

<style>
  .status-dot {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
    font-size: var(--size-subtitle);
    line-height: 1.3;
    color: var(--text-variant);
  }

  .dot {
    flex: 0 0 auto;
    width: 8px;
    height: 8px;
    border-radius: var(--radius-full);
    background: var(--text-variant);
  }

  .status-dot[data-tone='live'] .dot {
    background: var(--live);
  }

  .status-dot[data-tone='attention'] .dot {
    background: var(--warning);
  }

  .word {
    min-width: 0;
  }
</style>

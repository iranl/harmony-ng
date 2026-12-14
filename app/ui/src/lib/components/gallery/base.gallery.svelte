<script lang="ts">
  import Badge from '../Badge.svelte';
  import Button from '../Button.svelte';
  import Chip from '../Chip.svelte';
  import EmptyState from '../EmptyState.svelte';
  import IconButton from '../IconButton.svelte';
  import IconTile from '../IconTile.svelte';
  import ListGroup from '../ListGroup.svelte';
  import ListRow from '../ListRow.svelte';
  import Progress from '../Progress.svelte';
  import RadioGroup from '../RadioGroup.svelte';
  import ScreenTitle from '../ScreenTitle.svelte';
  import SectionLabel from '../SectionLabel.svelte';
  import SelectField from '../SelectField.svelte';
  import StatusDot from '../StatusDot.svelte';
  import Stepper from '../Stepper.svelte';
  import SwitchRow from '../SwitchRow.svelte';
  import TextField from '../TextField.svelte';

  let switchOn = $state(true);
  let activitySwitch = $state(false);
  let choice = $state<string | number>('living');
  let filterOn = $state(true);
  let delay = $state(30);
  let name = $state('Living room');
  let password = $state('');
  let press = $state('tap');

  const presses = [
    { value: 'tap', label: 'Tap' },
    { value: 'hold', label: 'Hold' },
  ];

  const rooms = [
    { value: 'living', label: 'Living room', description: 'TV, soundbar and lights' },
    { value: 'bedroom', label: 'Bedroom', description: 'TV only' },
    { value: 'office', label: 'Office', description: 'Monitor and speakers' },
  ];
</script>

{#snippet playIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
    <path d="M8 5l11 7-11 7z" />
  </svg>
{/snippet}

{#snippet plusIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
    <path d="M12 5v14M5 12h14" />
  </svg>
{/snippet}

{#snippet settingsIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
    <path d="M12 15a3 3 0 100-6 3 3 0 000 6z" />
    <path d="M4 12h2m12 0h2M12 4v2m0 12v2" />
  </svg>
{/snippet}

{#snippet titleAction()}
  <Button variant="tonal" size="small">Add device</Button>
{/snippet}

{#snippet emptyIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
    <path d="M4 7h16v12H4z" />
    <path d="M9 7V5h6v2" />
  </svg>
{/snippet}

{#snippet emptyAction()}
  <Button>Add your first device</Button>
{/snippet}

{#snippet rowTile()}
  <IconTile icon={settingsIcon} active />
{/snippet}

{#snippet rowTrailing()}
  <StatusDot label="Connected" tone="live" />
{/snippet}

{#snippet rowMenu()}
  <IconButton aria-label="More options for Remotes" icon={settingsIcon} />
{/snippet}

<div class="gallery">
  <!-- The ScreenTitle sample below is the page's h1; this title and the sections sit under it. -->
  <h2 class="gallery-title">Base components</h2>

  <section>
    <SectionLabel label="Screen title" level={3} />
    <ScreenTitle
      title="Everything is off"
      subtitle="What do you want to do?"
      statusLabel="Connected"
      status="live"
      action={titleAction}
    />
  </section>

  <section>
    <SectionLabel label="Buttons" level={3} />
    <div class="row">
      <Button>Filled</Button>
      <Button variant="tonal">Tonal</Button>
      <Button variant="outlined">Outlined</Button>
      <Button variant="text">Text</Button>
      <Button variant="power">Power</Button>
      <Button variant="inverse">Inverse</Button>
    </div>
    <div class="row">
      <Button size="small">Small</Button>
      <Button size="large">Large</Button>
      <Button loading>Loading</Button>
      <Button disabled>Disabled</Button>
    </div>
    <div class="row">
      <IconButton aria-label="Add device" icon={plusIcon} />
      <IconButton aria-label="Add device (disabled)" icon={plusIcon} disabled />
      <IconButton aria-label="Add device (ghost)" icon={plusIcon} variant="ghost" />
    </div>
  </section>

  <section>
    <SectionLabel label="Fields" level={3} />
    <div class="stack">
      <TextField label="Device name" bind:value={name} hint="Shown in the device list." />
      <TextField
        label="Hub address"
        value="192.168.1.20"
        error="The Hub did not answer at this address."
      />
      <TextField
        label="Password"
        type="password"
        bind:value={password}
        showPasswordLabel="Show password"
        hidePasswordLabel="Hide password"
      />
      <Stepper
        label="Delay before the next command"
        decrementLabel="Decrease delay"
        incrementLabel="Increase delay"
        bind:value={delay}
        min={0}
        max={120}
        step={5}
        hint="Seconds, in steps of five."
      />
      <SelectField label="Press" options={presses} bind:value={press} />
    </div>
  </section>

  <section>
    <SectionLabel label="Switches and radios" level={3} />
    <div class="stack">
      <SwitchRow
        label="Wi-Fi"
        description="Connected to the living room network"
        bind:checked={switchOn}
      />
      <SwitchRow
        label="Start the activity on boot"
        description="Only when the Hub restarts"
        bind:checked={activitySwitch}
      />
      <RadioGroup label="Default room" options={rooms} bind:value={choice} />
    </div>
  </section>

  <section>
    <SectionLabel label="Chips and badges" level={3} />
    <div class="row">
      <Chip label="TV on" />
      <Chip label="HDMI 2" />
      <Chip label="Vol 35" />
      <Chip label="Playing" />
    </div>
    <div class="row">
      <Chip label="Bluetooth" />
      <Chip label="Infrared" variant="filter" bind:selected={filterOn} />
      <Badge label="IR" />
      <Badge label="Network" />
      <Badge label="Home Assistant" />
      <Badge label="Admin" />
    </div>
    <div class="row">
      <StatusDot label="Running" tone="live" />
      <StatusDot label="State unknown" tone="attention" />
      <StatusDot label="Off" tone="inactive" />
    </div>
  </section>

  <section>
    <SectionLabel label="List group" id="gallery-list-label" level={3} />
    <ListGroup labelledby="gallery-list-label">
      <ListRow
        title="Living room Hub"
        subtitle="4.3.1 · connected"
        leading={rowTile}
        trailing={rowTrailing}
        chevron
      />
      <ListRow
        title="Remotes"
        subtitle="Harmony Elite · 87%"
        leading={rowTile}
        trailing={rowMenu}
        onclick={() => (activitySwitch = !activitySwitch)}
      />
      <ListRow
        title="Network"
        subtitle="Wi-Fi · 192.168.1.20"
        value="Connected"
        leading={rowTile}
        chevron
        href="#network"
      />
    </ListGroup>

    <div class="row">
      <IconTile icon={playIcon} label="Play" />
      <IconTile icon={playIcon} active label="Playing activity" />
    </div>
  </section>

  <section>
    <SectionLabel label="Progress" level={3} />
    <div class="stack">
      <Progress label="Saving the activity" />
      <Progress label="Updating the remote" variant="stepped" value={3} max={5} />
    </div>
  </section>

  <section>
    <SectionLabel label="Empty state" level={3} />
    <EmptyState
      icon={emptyIcon}
      message="No devices yet. Add one to start building activities."
      action={emptyAction}
    />
  </section>
</div>

<style>
  .gallery {
    display: flex;
    flex-direction: column;
    gap: var(--space-6);
    max-width: 720px;
    margin: 0 auto;
    padding: var(--gutter);
  }

  section {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .gallery-title {
    margin: 0;
    font-size: var(--size-screen-title);
    font-weight: 500;
  }

  .row {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .stack {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>

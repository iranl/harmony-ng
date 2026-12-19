<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import Disclosure from '../../../lib/components/Disclosure.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { NetworkStatus } from '../../../lib/services/types';
  import { activeLink } from './network-form';

  /**
   * The network as the Hub sees it (docs/UI_INVENTORY.md 13.01, 13.02): the link in use, its
   * address, the USB port, the Ethernet adapter and the Wi-Fi, then `ifconfig` and the routes.
   */
  interface Props {
    status: NetworkStatus;
    /** The interface counters and routes of `GET /api/system-info`; empty until read. */
    routes: string;
    onrefresh: () => void;
  }

  let { status, routes, onrefresh }: Props = $props();

  const link = $derived(activeLink(status));

  // Both interfaces up on different addresses: the one in use first, then each.
  const address = $derived(
    status.eth_ip && status.wifi_ip && status.eth_ip !== status.wifi_ip
      ? t('network.ip_both', { ip: status.ip, ethernet: status.eth_ip, wifi: status.wifi_ip })
      : status.ip || '–',
  );

  const usbPort = $derived(
    t(
      status.eth_onboard
        ? 'network.usb_onboard'
        : status.usb_host_mode
          ? 'network.usb_host'
          : 'network.usb_device',
    ),
  );

  const ethernet = $derived.by(() => {
    if (!status.eth_present) return t('network.ethernet_none');
    const kind = t(status.eth_onboard ? 'network.ethernet_port' : 'network.ethernet_adapter');
    if (!status.eth_carrier) return t('network.ethernet_unplugged', { kind });
    return status.eth_ip
      ? t('network.ethernet_connected', { kind, ip: status.eth_ip })
      : t('network.ethernet_acquiring', { kind });
  });

  const wifi = $derived(
    status.wifi_connected
      ? t('network.wifi_connected', { ssid: status.wifi_ssid ?? '', ip: status.wifi_ip ?? '' })
      : t('network.wifi_disconnected'),
  );
</script>

<SectionLabel label={t('network.status')} id="network-status-label" />
<ListGroup labelledby="network-status-label">
  <ListRow
    title={t('network.connection')}
    subtitle={t(link.key, { iface: link.iface })}
    value={status.connection_type}
  />
  <ListRow title={t('network.ip')} valueDirection="ltr" value={address} />
  <ListRow title={t('network.netmask')} valueDirection="ltr" value={status.netmask || '–'} />
  <ListRow title={t('network.gateway')} valueDirection="ltr" value={status.gateway || '–'} />
  <ListRow title={t('network.mac')} valueDirection="ltr" value={status.mac || '–'} />
  <ListRow title={t('network.usb_port')} value={usbPort} />
  <ListRow title={t('network.ethernet')} subtitle={ethernet} />
  <ListRow title={t('network.wifi')} subtitle={wifi} />
</ListGroup>
<p class="hint">{t('network.priority_hint')}</p>
<div class="actions">
  <Button variant="text" onclick={onrefresh}>{t('network.refresh')}</Button>
</div>

<Disclosure title={t('network.ifconfig')}>
  <CodeBlock
    label={t('network.ifconfig')}
    text={status.ifconfig?.trim() || t('network.ifconfig_empty')}
    wrap={false}
  />
</Disclosure>
<Disclosure title={t('network.routes')}>
  <CodeBlock
    label={t('network.routes')}
    text={routes.trim() || t('network.routes_empty')}
    wrap={false}
  />
</Disclosure>

<style>
  .hint {
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }

  .actions {
    display: flex;
    justify-content: flex-end;
  }
</style>

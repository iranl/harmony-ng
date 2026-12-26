import type { HubHttpClient, HubRequestOptions } from './http';
import type {
  DiskSpace,
  HubLogs,
  HubServices,
  HubStatus,
  LogLevel,
  LogLevelState,
  LogSource,
  SystemInfo,
  UsbBootStatus,
  UsbStorageStatus,
} from './types';

type SystemHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** The Hub's own system: state, storage, services, logs and the actions of docs/API.md 1.3 to 1.10. */
export function getSystemInfo(http: SystemHttp): Promise<SystemInfo> {
  return http.get<SystemInfo>('/api/system-info');
}

/**
 * Uptime and free space at a glance (docs/API.md 1.1). The scan passes `options` to ask a Hub it
 * has no token for, with its own timeout and cancel.
 */
export function getHubStatus(
  http: Pick<HubHttpClient, 'get'>,
  options: Pick<HubRequestOptions, 'signal' | 'timeoutMs' | 'auth'> = {},
): Promise<HubStatus> {
  return http.get<HubStatus>('/api/status', options);
}

export function getDiskSpace(http: SystemHttp): Promise<DiskSpace> {
  return http.get<DiskSpace>('/api/disk-space');
}

/** The data and cache on a USB stick (docs/API.md 1.5); an older Hub answers 404. */
export function getUsbStorage(http: SystemHttp): Promise<UsbStorageStatus> {
  return http.get<UsbStorageStatus>('/api/usb-storage');
}

/**
 * Starts a USB storage action, which runs on the Hub in the background (`busy`): `scan` lists the
 * disks, `setup` erases `device` and moves the data onto it, `disable` goes back to the flash.
 */
export function usbStorageAction(
  http: SystemHttp,
  action: { action: 'scan' | 'disable' } | { action: 'setup'; device: string },
): Promise<unknown> {
  return http.post(
    '/api/usb-storage',
    action.action === 'setup' ? { ...action, confirm: true } : action,
  );
}

/** The systems on the USB stick U-Boot-NG boots (docs/USB_BOOT.md): read only on a stick boot. */
export function getUsbBoot(http: SystemHttp): Promise<UsbBootStatus> {
  return http.get<UsbBootStatus>('/api/usb-boot');
}

/** The system U-Boot-NG boots from the stick from the next start (`default`), or the flash (`off`). */
export function usbBootAction(
  http: SystemHttp,
  action: { action: 'default'; system: string } | { action: 'off' },
): Promise<UsbBootStatus> {
  return http.post<UsbBootStatus>('/api/usb-boot', action);
}

export function getServices(http: SystemHttp): Promise<HubServices> {
  return http.get<HubServices>('/api/services');
}

/** The RF receiver (`hub_rf`) or the Bluetooth stack (`hub_btstack`). */
export type HubService = 'rf' | 'bt';

export function setServiceEnabled(
  http: SystemHttp,
  service: HubService,
  enable: boolean,
): Promise<unknown> {
  return http.post(`/api/services/${service}-toggle`, { enable });
}

export function getLogs(http: SystemHttp, source: LogSource): Promise<HubLogs> {
  return http.get<HubLogs>(`/api/logs?source=${source}`);
}

export function setLogLevel(http: SystemHttp, level: LogLevel): Promise<LogLevelState> {
  return http.post<LogLevelState>('/api/system-action', { action: 'log_level', logLevel: level });
}

/** `409` while an update runs or after a failed kernel write: the Hub's message says which. */
export function rebootHub(http: SystemHttp): Promise<unknown> {
  return http.post('/api/system-action', { action: 'reboot' });
}

/** The word the user types to confirm the revert to the stock firmware (docs/API.md 1.10). */
export const FACTORY_RESET_WORD = 'RESET';

export function revertToStock(http: SystemHttp): Promise<unknown> {
  return http.post('/api/system-action', { action: 'factory_reset', confirm: FACTORY_RESET_WORD });
}

/**
 * Whether the Hub runs the stock Logitech kernel, the only one the revert to stock works on: a
 * Linux 6.18 Hub answers `409` (docs/API.md 1.10) and goes back with `tools/rollback_kernel6.py`.
 */
export function canRevertToStock(kernel: string): boolean {
  const major = /Linux version (\d+)\./.exec(kernel)?.[1];
  return major !== undefined && Number(major) < 5;
}

/** The kernel release out of `/proc/version`: `6.18.65-harmony`. */
export function kernelRelease(kernel: string): string {
  return /Linux version (\S+)/.exec(kernel)?.[1] ?? kernel;
}

/** The three load averages out of `/proc/loadavg`, which also carries the task counts. */
export function loadAverages(loadavg: string): string {
  return loadavg.trim().split(/\s+/).slice(0, 3).join(' ');
}

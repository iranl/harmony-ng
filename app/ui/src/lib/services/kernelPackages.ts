import type { HubHttpClient } from './http';
import type { KernelPackage, KernelPackagesStatus } from './types';

/**
 * Kernel module packages (docs/KERNEL_PACKAGES.md, docs/API.md 1.5): drivers the Hub downloads
 * from its update source when it needs them (USB storage, USB Wi-Fi adapters). The Hub installs
 * them by itself; the UI shows the state and offers the action that resolves a stuck one.
 */
export function getKernelPackages(http: HubHttpClient): Promise<KernelPackagesStatus> {
  return http.get<KernelPackagesStatus>('/api/kernel-packages');
}

export function kernelPackageAction(
  http: HubHttpClient,
  action: 'install' | 'remove',
  name: string,
): Promise<unknown> {
  return http.post('/api/kernel-packages', { action, name });
}

/** What a package row shows, and the action it offers (`install`, `update` or none). */
export type KernelPackageState =
  'installing' | 'installed' | 'restart' | 'update' | 'needed' | 'missing';

export function kernelPackageState(
  status: KernelPackagesStatus,
  pkg: KernelPackage,
): KernelPackageState {
  if (pkg.installed) return pkg.restart_needed ? 'restart' : 'installed';
  if (status.busy) return 'installing';
  if (status.update_required) return 'update';
  return pkg.needed ? 'needed' : 'missing';
}

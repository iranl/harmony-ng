import { SvelteMap } from 'svelte/reactivity';
import type { HubHttpClient } from './http';
import type {
  CustomIconLimits,
  CustomIconsResponse,
  DeleteCustomIconResponse,
  UploadCustomIconRequest,
  UploadCustomIconResponse,
  UsbStorageStatus,
} from './types';

/** Internal flash defaults matching docs/API.md 1.8. */
export const CUSTOM_ICON_MAX_BYTES = 16 * 1024;
export const CUSTOM_ICON_MAX_COUNT = 128;
export const CUSTOM_ICON_MAX_TOTAL_BYTES = 512 * 1024;

export const DEFAULT_CUSTOM_ICON_LIMITS: CustomIconLimits = {
  max_icon_bytes: CUSTOM_ICON_MAX_BYTES,
  max_count: CUSTOM_ICON_MAX_COUNT,
  max_total_bytes: CUSTOM_ICON_MAX_TOTAL_BYTES,
};

/** Bounds offered in the UI when USB storage (`mode === 'usb'`) is active. */
export const USB_ICON_LIMIT_BOUNDS = {
  minIconKb: 4,
  maxIconKb: 256,
  minCount: 16,
  maxCount: 2048,
  minTotalKb: 128,
  maxTotalKb: 65536,
} as const;

export function effectiveIconLimits(
  response: Pick<CustomIconsResponse, 'limits'> | null | undefined,
): CustomIconLimits {
  const limits = response?.limits;
  if (
    limits &&
    Number.isFinite(limits.max_icon_bytes) &&
    limits.max_icon_bytes > 0 &&
    Number.isFinite(limits.max_count) &&
    limits.max_count > 0 &&
    Number.isFinite(limits.max_total_bytes) &&
    limits.max_total_bytes > 0
  ) {
    return limits;
  }
  return DEFAULT_CUSTOM_ICON_LIMITS;
}

export function getUsbStorageStatus(http: HubHttpClient): Promise<UsbStorageStatus> {
  return http.get<UsbStorageStatus>('/api/usb-storage');
}

export function listHubIcons(http: HubHttpClient): Promise<string[]> {
  return http.get<string[]>('/api/icons');
}

export function normalizeCustomIconsResponse(raw: unknown): CustomIconsResponse {
  if (Array.isArray(raw)) {
    return { ok: true, icons: raw as CustomIconsResponse['icons'] };
  }
  if (raw && typeof raw === 'object') {
    const obj = raw as Partial<CustomIconsResponse>;
    return {
      ok: obj.ok ?? true,
      icons: Array.isArray(obj.icons) ? obj.icons : [],
      limits: obj.limits,
    };
  }
  return { ok: true, icons: [] };
}

export async function listCustomIcons(http: HubHttpClient): Promise<CustomIconsResponse> {
  const raw = await http.get<unknown>('/api/custom-icons');
  return normalizeCustomIconsResponse(raw);
}

/** Reads active custom icon limits from `GET /api/settings`, falling back to flash defaults. */
export async function getCustomIconLimits(http: HubHttpClient): Promise<CustomIconLimits> {
  try {
    const settings = await http.get<Partial<Record<string, unknown>>>('/api/settings');
    const maxBytes = Number(settings?.custom_icon_max_bytes);
    const maxCount = Number(settings?.custom_icon_max_count);
    const maxTotal = Number(settings?.custom_icon_max_total_bytes);
    if (
      Number.isFinite(maxBytes) &&
      maxBytes > 0 &&
      Number.isFinite(maxCount) &&
      maxCount > 0 &&
      Number.isFinite(maxTotal) &&
      maxTotal > 0
    ) {
      return {
        max_icon_bytes: maxBytes,
        max_count: maxCount,
        max_total_bytes: maxTotal,
      };
    }
  } catch {
    // Older Hubs or non-admin callers fall back cleanly to defaults.
  }
  return DEFAULT_CUSTOM_ICON_LIMITS;
}

/**
 * The icons uploaded since the app started, by file name: a new picture of a device or an activity
 * has the name of the one before, so its address needs something new for the browser to read it.
 */
export const uploadedIconVersions = new SvelteMap<string, number>();

export async function uploadCustomIcon(
  http: HubHttpClient,
  request: UploadCustomIconRequest,
): Promise<UploadCustomIconResponse> {
  const reply = await http.post<UploadCustomIconResponse>('/api/custom-icons', request);
  uploadedIconVersions.set(reply.filename, Date.now());
  return reply;
}

export function deleteCustomIcon(
  http: HubHttpClient,
  filename: string,
): Promise<DeleteCustomIconResponse> {
  const qs = new URLSearchParams({ filename });
  return http.delete<DeleteCustomIconResponse>(`/api/custom-icons?${qs.toString()}`);
}

export function fetchIconViaProxy(
  http: HubHttpClient,
  url: string,
  signal?: AbortSignal,
): Promise<Blob> {
  const qs = new URLSearchParams({ url });
  return http.getBlob(`/api/custom-icons/proxy-fetch?${qs.toString()}`, {
    signal,
    timeoutMs: 25000,
  });
}

export function pushIconToRemotes(
  http: HubHttpClient,
  id: string,
  type = 'activity',
  slot = 0,
): Promise<unknown> {
  const qs = new URLSearchParams({ id, type, slot: String(slot) });
  return http.post(`/api/rf/push-icon?${qs.toString()}`, {});
}

/**
 * Persists custom icon storage limits in Hub settings (intended for `mode === 'usb'`).
 * Older Hubs ignore unknown keys or return an error which callers can surface.
 */
export function saveCustomIconLimits(
  http: HubHttpClient,
  limits: CustomIconLimits,
): Promise<unknown> {
  return http.post('/api/settings', {
    custom_icon_max_bytes: Math.round(limits.max_icon_bytes),
    custom_icon_max_count: Math.round(limits.max_count),
    custom_icon_max_total_bytes: Math.round(limits.max_total_bytes),
  });
}

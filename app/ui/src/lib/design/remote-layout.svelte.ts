import { appStorage, type KeyValueStorage } from '../services/storage';

export type RemoteLayoutPreference = 'standard' | 'split';
const storageKey = 'remote-layout';

export function isRemoteLayout(value: unknown): value is RemoteLayoutPreference {
  return value === 'standard' || value === 'split';
}

export function createRemoteLayoutStore(storage: Pick<KeyValueStorage, 'get' | 'set'>) {
  const stored = storage.get(storageKey);
  let preference = $state<RemoteLayoutPreference>(isRemoteLayout(stored) ? stored : 'standard');
  return {
    get preference() {
      return preference;
    },
    setPreference(value: RemoteLayoutPreference) {
      preference = value;
      storage.set(storageKey, value);
    },
  };
}

let instance: ReturnType<typeof createRemoteLayoutStore> | undefined;
export function initRemoteLayout() {
  return (instance ??= createRemoteLayoutStore(appStorage()));
}

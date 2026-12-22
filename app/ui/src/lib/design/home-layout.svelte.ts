import { appStorage } from '../services/storage';

const key = 'home-layout';
let preference = $state<'standard' | 'classic'>();

export const homeLayout = {
  get classic() {
    return (preference ?? appStorage().get(key)) === 'classic';
  },
  select(value: string) {
    if (value !== 'standard' && value !== 'classic') return;
    preference = value;
    appStorage().set(key, value);
  },
};

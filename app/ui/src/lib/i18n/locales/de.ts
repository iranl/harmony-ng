import type { Catalog } from './en';

const de: Catalog = {
  terms: {
    activity: 'Aktion',
    device: 'Gerät',
    command: 'Befehl',
    input: 'Eingang',
    remote: 'Fernbedienung',
    hub: 'Hub',
    turn_off: 'Ausschalten',
    fix_it: 'Beheben',
  },
  nav: {
    remote: 'Fernbedienung',
    activities: 'Aktionen',
    devices: 'Geräte',
    settings: 'Einstellungen',
  },
  actions: {
    save: 'Speichern',
    cancel: 'Abbrechen',
    close: 'Schließen',
    retry: 'Wiederholen',
    delete: 'Löschen',
    back: 'Zurück',
    show_password: 'Passwort anzeigen',
    hide_password: 'Passwort ausblenden',
  },
  counts: {
    activities: {
      one: '{count} Aktion',
      other: '{count} Aktionen',
    },
  },
  errors: {
    generic: 'Etwas ist schiefgelaufen: {error}',
  },
};

export default de;

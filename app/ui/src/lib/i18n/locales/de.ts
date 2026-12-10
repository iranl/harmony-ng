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
  app: {
    name: 'Harmony-NG',
    loading: 'Wird geladen…',
  },
  nav: {
    remote: 'Fernbedienung',
    activities: 'Aktionen',
    devices: 'Geräte',
    settings: 'Einstellungen',
    primary: 'Hauptnavigation',
    not_found: 'Seite nicht gefunden',
    not_found_body: 'Die Adresse gehört zu keinem Bildschirm.',
    open_remote: 'Fernbedienung öffnen',
    route_error: 'Dieser Bildschirm konnte nicht geladen werden.',
  },
  screen: {
    activity_editor: 'Aktion bearbeiten',
    device: 'Gerät',
    device_commands: 'Befehle',
    settings_section: 'Einstellungen',
    remote_settings: 'Fernbedienung',
    gallery: 'Komponentengalerie',
    placeholder: 'Dieser Bildschirm ist noch nicht verfügbar.',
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
    hub_unreachable: 'Hub nicht erreichbar',
    hub_sign_in: 'Anmeldung an diesem Hub erforderlich',
  },
};

export default de;

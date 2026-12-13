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
  kpkg: {
    title: 'Treiber',
    usb_storage: 'USB-Speicher',
    usb_wifi: 'USB-WLAN-Adapter',
    installing: 'Wird von der Update-Quelle installiert…',
    installed: 'Installiert',
    restart: 'Installiert: Hub neu starten, um den Adapter zu nutzen',
    needed_adapter: 'Adapter {driver} gefunden: Treiber installieren, um ihn zu nutzen',
    needed_usb_data: 'Die Daten liegen auf einem USB-Stick: Treiber installieren',
    missing: 'Nicht installiert: der Hub lädt sie bei Bedarf',
    failed: 'Letzter Versuch fehlgeschlagen: {message}',
    update_required: 'Kommt mit dem neueren System der Update-Quelle: Hub aktualisieren',
    install: 'Installieren',
    remove: 'Entfernen',
    update: 'Hub aktualisieren',
    updating: 'Update gestartet: der Hub startet danach neu',
  },
  errors: {
    generic: 'Etwas ist schiefgelaufen: {error}',
    hub_unreachable: 'Hub nicht erreichbar',
    hub_sign_in: 'Anmeldung an diesem Hub erforderlich',
  },
};

export default de;

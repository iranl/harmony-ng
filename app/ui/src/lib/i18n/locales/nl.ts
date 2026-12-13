import type { Catalog } from './en';

const nl: Catalog = {
  terms: {
    activity: 'Activiteit',
    device: 'Apparaat',
    command: 'Commando',
    input: 'Ingang',
    remote: 'Afstandsbediening',
    hub: 'Hub',
    turn_off: 'Uitschakelen',
    fix_it: 'Oplossen',
  },
  app: {
    name: 'Harmony-NG',
    loading: 'Laden…',
  },
  nav: {
    remote: 'Afstandsbediening',
    activities: 'Activiteiten',
    devices: 'Apparaten',
    settings: 'Instellingen',
    primary: 'Hoofdnavigatie',
    not_found: 'Pagina niet gevonden',
    not_found_body: 'Het adres hoort bij geen enkel scherm.',
    open_remote: 'Afstandsbediening openen',
    route_error: 'Dit scherm kon niet worden geladen.',
  },
  screen: {
    activity_editor: 'Activiteit bewerken',
    device: 'Apparaat',
    device_commands: 'Commando’s',
    settings_section: 'Instellingen',
    remote_settings: 'Afstandsbediening',
    gallery: 'Componentengalerij',
    placeholder: 'Dit scherm is nog niet beschikbaar.',
  },
  actions: {
    save: 'Opslaan',
    cancel: 'Annuleren',
    close: 'Sluiten',
    retry: 'Opnieuw proberen',
    delete: 'Verwijderen',
    back: 'Terug',
    show_password: 'Wachtwoord tonen',
    hide_password: 'Wachtwoord verbergen',
  },
  counts: {
    activities: {
      one: '{count} activiteit',
      other: '{count} activiteiten',
    },
  },
  kpkg: {
    title: "Stuurprogramma's",
    usb_storage: 'USB-opslag',
    usb_wifi: 'USB-wifi-adapter',
    installing: 'Wordt van de updatebron geïnstalleerd…',
    installed: 'Geïnstalleerd',
    restart: 'Geïnstalleerd: herstart de Hub om de adapter te gebruiken',
    needed_adapter: "Adapter {driver} gevonden: installeer de stuurprogramma's om hem te gebruiken",
    needed_usb_data: "De gegevens staan op een USB-stick: installeer de stuurprogramma's",
    missing: 'Niet geïnstalleerd: de Hub downloadt het wanneer nodig',
    failed: 'Laatste poging mislukt: {message}',
    update_required: 'Komt met het nieuwere systeem van de updatebron: werk de Hub bij',
    install: 'Installeren',
    remove: 'Verwijderen',
    update: 'Hub bijwerken',
    updating: 'Update gestart: de Hub herstart als die klaar is',
  },
  errors: {
    generic: 'Er is iets misgegaan: {error}',
    hub_unreachable: 'Hub onbereikbaar',
    hub_sign_in: 'Aanmelden vereist op deze Hub',
  },
};

export default nl;

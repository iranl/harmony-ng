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
  nav: {
    remote: 'Afstandsbediening',
    activities: 'Activiteiten',
    devices: 'Apparaten',
    settings: 'Instellingen',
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
  errors: {
    generic: 'Er is iets misgegaan: {error}',
  },
};

export default nl;

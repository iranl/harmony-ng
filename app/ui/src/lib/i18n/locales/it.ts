import type { Catalog } from './en';

const it: Catalog = {
  terms: {
    activity: 'Attività',
    device: 'Dispositivo',
    command: 'Comando',
    input: 'Ingresso',
    remote: 'Telecomando',
    hub: 'Hub',
    turn_off: 'Spegni',
    fix_it: 'Risolvi',
  },
  nav: {
    remote: 'Telecomando',
    activities: 'Attività',
    devices: 'Dispositivi',
    settings: 'Impostazioni',
  },
  actions: {
    save: 'Salva',
    cancel: 'Annulla',
    close: 'Chiudi',
    retry: 'Riprova',
    delete: 'Elimina',
    back: 'Indietro',
    show_password: 'Mostra password',
    hide_password: 'Nascondi password',
  },
  counts: {
    activities: {
      one: '{count} attività',
      other: '{count} attività',
    },
  },
  errors: {
    generic: 'Qualcosa è andato storto: {error}',
  },
};

export default it;

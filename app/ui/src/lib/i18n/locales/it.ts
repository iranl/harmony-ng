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
  app: {
    name: 'Harmony-NG',
    loading: 'Caricamento…',
  },
  nav: {
    remote: 'Telecomando',
    activities: 'Attività',
    devices: 'Dispositivi',
    settings: 'Impostazioni',
    primary: 'Navigazione principale',
    not_found: 'Pagina non trovata',
    not_found_body: 'L’indirizzo non corrisponde a nessuna schermata.',
    open_remote: 'Apri il telecomando',
    route_error: 'Impossibile caricare questa schermata.',
  },
  screen: {
    activity_editor: 'Modifica attività',
    device: 'Dispositivo',
    device_commands: 'Comandi',
    settings_section: 'Impostazioni',
    remote_settings: 'Telecomando',
    gallery: 'Galleria dei componenti',
    placeholder: 'Questa schermata arriverà in una fase successiva.',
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
    hub_unreachable: 'Hub irraggiungibile',
  },
};

export default it;

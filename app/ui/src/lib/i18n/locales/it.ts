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
    placeholder: 'Questa schermata non è ancora disponibile.',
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
  kpkg: {
    title: 'Driver',
    usb_storage: 'Archiviazione USB',
    usb_wifi: 'Adattatore Wi-Fi USB',
    installing: 'Installazione dalla sorgente degli aggiornamenti…',
    installed: 'Installato',
    restart: "Installato: riavvia l'Hub per usare l'adattatore",
    needed_adapter: 'Adattatore {driver} trovato: installa i suoi driver per usarlo',
    needed_usb_data: 'I dati sono su una chiavetta USB: installa i suoi driver',
    missing: "Non installato: l'Hub lo scarica quando serve",
    failed: 'Ultimo tentativo non riuscito: {message}',
    update_required:
      "Arriva con il sistema più recente della sorgente degli aggiornamenti: aggiorna l'Hub",
    install: 'Installa',
    remove: 'Rimuovi',
    update: "Aggiorna l'Hub",
    updating: "Aggiornamento avviato: l'Hub si riavvia al termine",
  },
  session: {
    title: 'Accedi',
    username: 'Nome utente',
    password: 'Password',
    submit: 'Accedi',
    invalid: 'Nome utente o password errati.',
    locked: {
      one: 'Troppi tentativi: riprova tra {count} secondo.',
      other: 'Troppi tentativi: riprova tra {count} secondi.',
    },
    unreachable: 'L’Hub non ha risposto: controlla la connessione e riprova.',
  },
  errors: {
    generic: 'Qualcosa è andato storto: {error}',
    hub_unreachable: 'Hub irraggiungibile',
    hub_sign_in: 'Accesso richiesto su questo Hub',
  },
};

export default it;

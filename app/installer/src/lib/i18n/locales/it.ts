import type { InstallerCatalog } from './en';

const it: InstallerCatalog = {
  start: {
    title: 'Installa Harmony-NG su un Hub',
    intro:
      'Harmony-NG sostituisce il software di un Logitech Harmony Hub. Il firmware originale viene salvato e verificato prima di installare Harmony-NG.',
    needs: 'Cosa serve',
    need_link: 'Un cavo USB dati, oppure l’Hub sulla stessa rete di questo computer',
    need_wifi: 'Il nome e la password della rete Wi-Fi a cui l’Hub si collegherà',
    need_power: 'L’Hub collegato alla corrente per tutta l’installazione',
    python: 'Python {version} su questo computer',
    script: 'Programma di installazione: {path}',
    script_missing:
      'install_hub.py non è stato trovato accanto a questa app. Sceglilo nella cartella tools della release di Harmony-NG.',
    choose_script: 'Scegli install_hub.py',
    picked:
      'Questo file viene eseguito come programma su questo computer: sceglilo solo da una release di Harmony-NG.',
    python_missing:
      'Serve Python 3.13 o più recente e non è stato trovato. Installalo da python.org, poi riapri questa app.',
    python_too_old:
      'Python {version} è troppo vecchio. Installa Python 3.13 o più recente da python.org, poi riapri questa app.',
    begin: 'Inizia',
    fresh: 'Hub usato: inizia senza dispositivi né attività',
    fresh_hint:
      'Lascia fuori da Harmony-NG la configurazione Logitech del proprietario precedente. Sceglilo prima della prima installazione: da questa app non si può annullare.',
    stopped: 'L’installazione è stata interrotta.',
  },
  steps: {
    label: 'Passaggi dell’installazione',
    detect: 'Trova l’Hub',
    wifi: 'Wi-Fi',
    root: 'Apri l’Hub',
    backup: 'Backup del firmware originale',
    deploy: 'Installa Harmony-NG',
    kernel6: 'Sistema Linux 6.18',
    verify: 'Verifica l’Hub',
  },
  status: {
    waiting: 'In attesa',
    running: 'In corso',
    percent: '{percent}%',
    done: 'Fatto',
    skipped: 'Saltato',
    failed: 'Non riuscito',
  },
  run: {
    title: 'Installazione di Harmony-NG',
    writing: 'L’Hub è in fase di scrittura: lascialo collegato.',
    stopping:
      'Interruzione in corso. Il passaggio in corso ha fino a un minuto per completare la pulizia; la scrittura del sistema Linux 6.18 non viene mai interrotta.',
    stopping_quit:
      'Interruzione in corso, poi l’app si chiude. Il passaggio in corso ha fino a un minuto per completare la pulizia; la scrittura del sistema Linux 6.18 non viene mai interrotta.',
    stopping_kill:
      'Interruzione in corso. Su Windows il passaggio in corso viene terminato subito, senza pulizia; la scrittura del sistema Linux 6.18 non viene mai interrotta.',
    stopping_quit_kill:
      'Interruzione in corso, poi l’app si chiude. Su Windows il passaggio in corso viene terminato subito, senza pulizia; la scrittura del sistema Linux 6.18 non viene mai interrotta.',
  },
  prompt: {
    submit: 'Continua',
    yes: 'Sì',
    no: 'No',
    choose: 'Scegli un’opzione.',
  },
  stop: {
    title: 'Interrompere l’installazione?',
    message:
      'L’Hub è in fase di scrittura. Interrompere ora può lasciarlo installato a metà: ricomincia per finire. Il backup del firmware originale viene conservato.',
    message_kill:
      'È in corso la scrittura dell’Hub. Su Windows, interrompere termina subito il passaggio in corso, senza pulizia: l’Hub può restare installato a metà, senza Harmony-NG in funzione, finché non ricominci. La scrittura del sistema Linux 6.18 non viene mai interrotta. Il backup del firmware originale viene conservato.',
    confirm: 'Interrompi',
    keep: 'Continua l’installazione',
  },
  done: {
    title: 'Harmony-NG è installato',
    address: 'Indirizzo dell’Hub',
    open_web_ui: 'Apri l’interfaccia web',
    backup: 'Backup del firmware originale',
    backup_hint: 'Conservalo: serve a rimettere il firmware originale sull’Hub.',
    remote_hint:
      'Harmony-NG funziona anche sui telecomandi Harmony con schermo: installane uno ora, o più tardi dalla schermata iniziale.',
  },
  remote: {
    open: 'Installa un telecomando',
    title: 'Installa Harmony-NG su un telecomando',
    intro:
      'Per Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home e Touch. Ogni passaggio si apre in una finestra del terminale, dove pone le sue domande e mostra l’avanzamento.',
    before: 'Prima di iniziare',
    unplug_hub: 'Scollega il cavo USB dell’Hub da questo computer',
    plug_remote:
      'Collega il telecomando con un cavo USB dati, alla porta inferiore (non alla base di ricarica)',
    steps: 'Passaggi',
    root: 'Apri il telecomando',
    root_hint:
      'Una volta per telecomando: dà accesso a questo computer e salva i suoi file originali.',
    kernel6: 'Sistema Linux 6.18',
    kernel6_hint:
      'Una volta per telecomando, dopo averlo aperto: circa 20 minuti con il backup. L’interfaccia di Harmony-NG funziona su di esso.',
    deploy: 'Installa Harmony-NG',
    deploy_hint: 'Installa l’interfaccia del telecomando. Eseguilo di nuovo per aggiornarla.',
    run: 'Esegui',
    run_step: 'Esegui: {step}',
    next_remote:
      'Un altro telecomando: scollega questo, collega il successivo ed esegui di nuovo i passaggi.',
    opened: '{step} è in esecuzione in una finestra del terminale: rispondi lì alle sue domande.',
    manual:
      'Non è stato possibile aprire una finestra del terminale. Esegui questi comandi in un terminale:',
    manual_detail: 'Il terminale ha risposto: {detail}',
    command: 'Comandi da eseguire',
    close_terminal: 'Il passaggio è terminato. Premi Invio per chiudere questa finestra.',
    guide: 'Guida dei telecomandi',
  },
  failed: {
    title: 'L’installazione si è interrotta',
    step: 'Al passaggio {step}',
    retry_hint: 'Riprova esegue di nuovo l’installazione.',
    invalid_line:
      'Il programma di installazione ha inviato una riga che questa app non sa leggere.',
    unsupported_version:
      'Questo programma di installazione è più recente di questa app. Usa l’app della stessa release di Harmony-NG.',
    no_result:
      'Il programma di installazione si è fermato senza dire come è finita l’installazione.',
  },
  hub: {
    address: 'Indirizzo dell’Hub per la prossima esecuzione: {address}',
    resume: 'Se l’Hub risponde a questo indirizzo, i passaggi che ha già vengono saltati.',
    forget: 'Dimentica questo indirizzo',
  },
  log: {
    title: 'Registro di debug',
    filter: 'Mostra',
    filter_debug: 'Debug',
    filter_info: 'Info',
    filter_warn: 'Avvisi',
    filter_error: 'Errori',
    level_debug: 'Debug',
    level_info: 'Info',
    level_warn: 'Avviso',
    level_error: 'Errore',
    copy: 'Copia',
    copied: 'Righe copiate',
    copy_failed: 'Non è stato possibile copiare le righe.',
    export: 'Esporta il registro',
    file: 'harmony-ng-installazione.log',
    saved: 'Registro salvato in {path}',
    save_failed: 'Non è stato possibile salvare il registro: {error}',
    empty: 'Ancora nessuna riga.',
    shown: 'Voci mostrate: {shown} di {total}',
  },
  errors: {
    python_missing: 'Python 3.13 o più recente non è stato trovato.',
    python_too_old: 'Python {version} è troppo vecchio: serve la 3.13 o più recente.',
    script_missing: '{path} non è stato trovato.',
    busy: 'Un’installazione è già in corso.',
    spawn: 'Il programma di installazione non è partito: {detail}',
    unknown: 'Qualcosa è andato storto: {detail}',
  },
};

export default it;

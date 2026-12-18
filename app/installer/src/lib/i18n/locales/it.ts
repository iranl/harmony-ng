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
    network: 'Hub sulla tua rete',
    searching: 'Ricerca degli Hub sulla tua rete…',
    none_found: 'Nessun Hub ha risposto sulla tua rete.',
    search_again: 'Cerca di nuovo',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Firmware originale · {address}',
    hub_stock_version: 'Firmware originale {version} · {address}',
    update: 'Aggiorna via rete',
    update_hub: 'Aggiorna {name} via rete',
    install: 'Installa',
    install_hub: 'Installa Harmony-NG su {name}',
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
      'Dopo aver aperto il telecomando, e di nuovo a ogni nuova versione di Harmony-NG: circa 20 minuti con il backup. L’interfaccia di Harmony-NG funziona su di esso.',
    deploy: 'Installa Harmony-NG',
    deploy_hint:
      'Installa l’interfaccia del telecomando. Eseguilo di nuovo a ogni nuova versione, dopo il sistema Linux 6.18.',
    run: 'Esegui',
    run_step: 'Esegui: {step}',
    next_remote:
      'Un altro telecomando: scollega questo, collega il successivo ed esegui di nuovo i passaggi.',
    no_answer:
      'Un telecomando configurato con una versione precedente potrebbe non rispondere una volta ricollegato: riavvialo con il cavo USB collegato, poi esegui di nuovo il passaggio.',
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
  script: {
    detect: {
      looking: 'Ricerca dell’Hub',
      ssh_system: 'L’Hub a {ip} risponde via SSH (sistema Linux 6.18)',
      ssh_ng3: 'L’Hub a {ip} risponde via SSH (kernel originale, Harmony-NG 3.x)',
      ssh_rooted: 'L’Hub a {ip} risponde via SSH (firmware originale, già aperto)',
      lan: 'Hub in rete a {ip} (non ancora aperto)',
      usb: 'Hub via USB',
      usb_ng: 'Hub via USB con Harmony-NG; root non accede ancora via SSH a {ip}',
      searching: 'Ricerca degli Hub sulla rete',
    },
    wifi: {
      rooted: 'L’Hub è già aperto',
      on_network: 'L’Hub è già in rete',
      harmony_ng: 'Harmony-NG è già in funzione sull’Hub',
      settings: 'Impostazioni Wi-Fi',
      kept: 'L’Hub mantiene il suo Wi-Fi (il passaggio successivo verifica che sia connesso)',
      set: 'Il passaggio successivo invia le impostazioni di «{ssid}» via USB',
    },
    root: {
      ssh_works: 'L’accesso root via SSH funziona già',
      rooting: 'Apertura dell’Hub (accesso SSH, backup del firmware originale)',
      usb_key: 'Installazione della tua chiave SSH via USB',
      done: 'L’accesso root via SSH funziona a {ip}',
    },
    backup: {
      ng3: 'L’Hub non ha più il firmware originale: Harmony-NG è installato',
      system: 'L’Hub non ha più il firmware originale: usa il sistema Linux 6.18',
      earlier: 'Fatto in precedenza: {path}',
      saving: 'Backup di /cache e /data',
      saved: 'Salvato e verificato: {path}',
    },
    kernel6: {
      kept: 'L’Hub mantiene il suo sistema Linux 6.18',
      switching: 'Passaggio al sistema Linux 6.18',
      updating: 'Aggiornamento del sistema Linux 6.18',
      unchanged: 'L’Hub ha già questo kernel e questo file system root',
      done: 'L’Hub usa il sistema Linux 6.18',
    },
    deploy: {
      deploying: 'Installazione di Harmony-NG',
      done: 'Harmony-NG installato',
    },
    verify: {
      checking: 'Verifica dei servizi e dell’interfaccia web',
      done: 'I servizi funzionano e l’interfaccia web risponde',
    },
    prompt: {
      host_key:
        'La chiave host SSH di {ip} è cambiata (Hub riaperto, ripristinato o sostituito?). Dimenticare la vecchia chiave e fidarsi della nuova?',
      hub_ip: 'L’indirizzo IP dell’Hub nella tua rete',
      method: 'Come è collegato l’Hub?',
      method_usb: 'Cavo USB (Harmony Hub)',
      method_lan: 'Solo rete (Harmony Pro 2400, o un Hub che l’USB non vede)',
      wifi_setup: 'Impostare ora il Wi-Fi dell’Hub? (No: è già sulla tua rete a 2,4 GHz)',
      wifi_ssid: 'Nome della rete Wi-Fi (2,4 GHz)',
      wifi_ssid_empty: 'Il nome della rete non può essere vuoto. Nome della rete Wi-Fi (2,4 GHz)',
      wifi_password: 'Password Wi-Fi di «{ssid}»',
      root_wifi_ssid: 'Nome della rete Wi-Fi (2,4 GHz)',
      root_wifi_password: 'Password Wi-Fi di «{ssid}»',
      battery:
        'L’Hub è alimentato da una fonte a batteria (power bank, portatile)? Un’interruzione di corrente mentre viene scritto il kernel può renderlo inutilizzabile.',
      battery_stock:
        'L’Hub è alimentato da una fonte a batteria (power bank, portatile)? Un’interruzione di corrente mentre viene scritto il kernel può renderlo inutilizzabile. Tutto il contenuto di /cache viene cancellato (il sistema Linux 6.18 ne crea uno nuovo; poi l’installazione rimette i file di Harmony-NG).',
      battery_old_layout:
        'L’Hub è alimentato da una fonte a batteria (power bank, portatile)? Un’interruzione di corrente mentre viene scritto il kernel può renderlo inutilizzabile. Tutto il contenuto di /cache tranne i flag di avvio viene cancellato (poi l’installazione rimette i file di Harmony-NG).',
      firmware_update:
        'Il firmware dell’Hub non è il più recente. Scaricare e installare prima l’ultimo firmware ufficiale ({version})?',
      icons:
        '{file} non è stato trovato. Crearlo ora (circa 1350 icone di dispositivi e attività, da un backup di un telecomando su questo computer se c’è, altrimenti dal firmware del telecomando di Logitech)?',
      fallback_wifi_ssid:
        'Nome della rete Wi-Fi di riserva (lascialo vuoto per saltare, solo Ethernet)',
      fallback_wifi_password: 'Password della rete Wi-Fi di riserva (vuota per una rete aperta)',
      method_update: 'Aggiorna {name} a {address} via rete (Harmony-NG)',
      method_install: 'Installa su {name} a {address} (firmware originale)',
    },
    error: {
      host_key_changed: 'La chiave host SSH di {ip} è cambiata.',
      unknown_kernel: '{ip} usa il kernel {release}: non è un Harmony Hub.',
      no_address: 'Non è stato indicato alcun indirizzo dell’Hub.',
      root_failed:
        'L’apertura dell’Hub si è interrotta (codice di uscita {status}); vedi il registro di debug.',
      no_ssh: 'L’Hub è stato aperto, ma root non accede via SSH a {ip}.',
      no_ssh_usb_key:
        'La chiave SSH è stata installata via USB, ma root non accede via SSH a {ip}.',
      usb_network:
        'L’Hub via USB esegue Harmony-NG, ma SSH non risponde né sulla sua rete USB ({ip}) né via Wi-Fi.',
      ssh_key: 'Nessuna chiave SSH da installare via USB: {error}',
      usb_key_failed:
        'L’Hub non ha accettato nessuna chiave SSH via USB (codice di uscita {status}); vedi il registro di debug.',
      backup_failed:
        'Nessun backup verificato del firmware originale: non viene scritto altro sull’Hub.',
      kernel6_required:
        'Questo Harmony-NG richiede il sistema Linux 6.18; l’Hub usa il kernel originale.',
      kernel6_failed:
        'La scrittura del sistema Linux 6.18 si è interrotta (codice di uscita {status}); vedi il registro di debug.',
      deploy_missing: 'deploy_hub.py non è stato trovato accanto al programma di installazione.',
      deploy_failed:
        'L’installazione di Harmony-NG si è interrotta (codice di uscita {status}); vedi il registro di debug.',
      verify_ssh:
        'La connessione SSH a {ip} non è riuscita: non è stato possibile verificare i servizi.',
      verify_daemon: 'hub_daemon non è in esecuzione sull’Hub.',
      verify_web: 'L’interfaccia web non risponde su {ip}:{port}.',
      internal: 'Errore imprevisto: {error}',
      no_ssh_client: 'Il client OpenSSH non è stato trovato ({missing}).',
      known_hosts: 'Il file known_hosts di SSH non è utilizzabile: {problem}',
      cancelled: 'Annullato: non è stato fatto altro.',
      cancelled_stop: 'Annullato: {stop}.',
      interrupted: 'Interrotto.',
      interrupted_stop: 'Interrotto: {stop}.',
      interrupted_step: 'Interrotto',
      ng_no_ssh: '{name} a {ip} ha Harmony-NG, ma root non accede via SSH da questo computer.',
    },
    hint: {
      host_key_changed:
        'Verifica che {ip} sia il tuo Hub, poi avvia di nuovo l’installazione e accetta la nuova chiave.',
      check_address: 'Verifica l’indirizzo dell’Hub.',
      enter_address: 'Inserisci l’indirizzo dell’Hub.',
      root_failed:
        'Correggi la causa indicata nel registro di debug, poi avvia di nuovo l’installazione.',
      no_ssh: 'Verifica che {ip} sia l’indirizzo dell’Hub, poi avvia di nuovo l’installazione.',
      usb_network:
        'Scollega il cavo USB, ricollegalo e attendi un minuto: questo computer deve configurare una scheda di rete per l’Hub (indirizzo 192.168.7.2). Poi avvia di nuovo l’installazione.',
      ssh_key: 'Correggi la chiave indicata, poi avvia di nuovo l’installazione.',
      usb_key_failed:
        'Se il registro di debug dice che l’Hub ha già una chiave, o l’Hub esegue Harmony-NG 3.x (che non accetta chiavi via USB), copia la chiave con cui l’Hub è stato aperto (i file harmony_owner_ nella cartella .ssh del computer che l’ha aperto) nella cartella .ssh di questo computer, poi avvia di nuovo l’installazione.',
      backup_failed:
        'Correggi la causa indicata nel registro di debug, poi avvia di nuovo l’installazione.',
      kernel6_required: 'Avvia di nuovo l’installazione con il sistema Linux 6.18.',
      deploy_missing: 'Usa il programma di installazione di un pacchetto di rilascio completo.',
      verify_ssh: 'Attendi che l’Hub torni disponibile, poi apri l’interfaccia web in un browser.',
      verify_daemon: 'Controlla /tmp/harmony-init.log sull’Hub.',
      verify_web:
        'Attendi un minuto e aprila in un browser; controlla /tmp/harmony-init.log sull’Hub.',
      kernel_write:
        'Leggi le ultime righe del registro di debug: se dicono che la scrittura del kernel non è riuscita, non riavviare l’Hub e avvia subito di nuovo l’installazione.',
      resume: 'Avvia di nuovo l’installazione: verifica l’Hub e salta i passaggi già fatti.',
      run_again: 'Avvia di nuovo l’installazione.',
      no_ssh_client:
        'Installa il client OpenSSH (Windows: Impostazioni > Funzionalità facoltative > Client OpenSSH), poi avvia di nuovo l’installazione.',
      known_hosts: 'Correggi il proprietario del file indicato.',
      ng_no_ssh:
        'Avvia l’installazione sul computer che ha installato Harmony-NG su questo Hub: ha la chiave SSH dell’Hub. Se l’Hub si è appena riavviato, attendi un minuto e riprova.',
    },
    stop: {
      killed: '{tool} è stato terminato a metà del suo passaggio',
      killed_restarted:
        '{tool} è stato terminato a metà del suo passaggio; i servizi dell’Hub sono stati riavviati',
      killed_not_restarted:
        '{tool} è stato terminato a metà del suo passaggio; non è stato possibile riavviare i servizi dell’Hub: esegui /data/harmony/init.sh start su {ip}',
      ended: '{tool} è stato fermato a metà del suo passaggio e lo ha concluso',
      timeout:
        '{tool} non ha concluso il suo passaggio entro {seconds} s ed è stato terminato: l’Hub potrebbe essere installato a metà',
      killed_half:
        '{tool} è stato terminato a metà del suo passaggio: l’Hub potrebbe essere installato a metà',
    },
  },
};

export default it;

import type { InstallerCatalog } from './en';

const it: InstallerCatalog = {
  start: {
    repair: 'Un Hub che non si avvia più',
    repair_hint:
      'Un Hub con il ripristino via USB (U-Boot-NG): riscrivi il suo sistema, via USB o, per un Hub Pro 2400, via rete.',
    title: 'Cosa vuoi installare?',
    intro:
      'Harmony-NG sostituisce il software del Logitech Harmony Hub e dei suoi telecomandi con schermo. I file originali vengono salvati e verificati prima di installare Harmony-NG.',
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
    uboot_ng: 'Installa anche il ripristino via USB (U-Boot-NG)',
    uboot_ng_hint:
      'Aggiunge un bootloader che permette di riparare via USB un Hub che non si avvia più, senza cavo seriale. Solo Harmony Hub, non il Pro 2400. Facoltativo: l’Hub funziona allo stesso modo anche senza. Con esso, tenere premuto Pair all’accensione avvia il ripristino via USB invece del ripristino di fabbrica.',
    stopped: 'L’installazione è stata interrotta.',
    network: 'Hub sulla tua rete',
    searching: 'Ricerca degli Hub sulla tua rete…',
    none_found: 'Nessun Hub ha risposto sulla tua rete.',
    search_again: 'Cerca di nuovo',
    address: 'L’Hub non è nell’elenco? Il suo indirizzo IP',
    address_hint: 'Per un Hub su un’altra rete o VLAN, che la ricerca non raggiunge.',
    address_use: 'Usa questo indirizzo',
    address_invalid: 'Inserisci un indirizzo IP come 192.168.1.20, o un nome host.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Firmware originale · {address}',
    hub_stock_version: 'Firmware originale {version} · {address}',
    update: 'Aggiorna via rete',
    update_hub: 'Aggiorna {name} via rete',
    install: 'Installa',
    install_hub: 'Installa Harmony-NG su {name}',
    usb: 'Un Hub via USB',
    remote: 'Un telecomando',
    remote_hint:
      'Un Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home o Touch, anche per un Hub installato prima',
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
  steps_remote: {
    detect: 'Trova il telecomando',
    root: 'Apri il telecomando',
    backup: 'Backup dei file originali',
    kernel6: 'Sistema Linux 6.18',
    deploy: 'Installa l’interfaccia del telecomando',
    verify: 'Controlla il telecomando',
    network: 'Rete USB',
  },
  status: {
    waiting: 'In attesa',
    running: 'In corso',
    percent: '{percent}%',
    done: 'Fatto',
    skipped: 'Saltato',
    failed: 'Non riuscito',
  },
  progress: {
    amount: '{done} di {total}',
    stalled: 'nessun dato da {time}',
    left: 'circa {time} rimanenti',
    left_soon: 'meno di un minuto rimanente',
    waited: '{elapsed} di {limit} al massimo',
  },
  run: {
    title_recovery: 'Riparazione dell’Hub',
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
    writing_remote: 'Il telecomando è in fase di scrittura: lascialo collegato al cavo USB.',
    uncut:
      'Il sistema Linux 6.18 è in scrittura: tieni l’Hub collegato. Questa parte non viene mai interrotta.',
    uncut_remote:
      'Il sistema Linux 6.18 è in scrittura: tieni il telecomando sul cavo USB. Questa parte non viene mai interrotta.',
    stopping_uncut:
      'Arresto appena il sistema Linux 6.18 è scritto: tieni il dispositivo collegato fino ad allora.',
    slow_link:
      'Il collegamento USB è lento ({rate} KB/s): un backup può richiedere un’ora. Collega il cavo a una porta del computer stesso, non a un hub, una docking station o un monitor, oppure prova un altro cavo dati.',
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
    message_remote:
      'Il telecomando è in fase di scrittura. Interrompere ora può lasciarlo installato a metà: ricomincia per finire. Il backup dei suoi file originali viene conservato.',
    message_kill_remote:
      'Il telecomando è in fase di scrittura. Su Windows, interrompere termina subito il passaggio in corso, senza pulizia: il telecomando può restare installato a metà finché non ricominci. La scrittura del sistema Linux 6.18 non viene mai interrotta. Il backup dei suoi file originali viene conservato.',
    message_uncut:
      'Il sistema Linux 6.18 è in scrittura. Interromperla potrebbe impedire all’Hub di avviarsi, quindi l’installazione si ferma solo alla fine di questa parte, entro pochi minuti. Tieni l’Hub collegato fino ad allora.',
    message_uncut_remote:
      'Il sistema Linux 6.18 è in scrittura. Interromperla potrebbe impedire al telecomando di avviarsi, quindi l’installazione si ferma solo alla fine di questa parte, entro pochi minuti. Tieni il telecomando sul cavo USB fino ad allora.',
    confirm_uncut: 'Ferma dopo questa parte',
  },
  done: {
    recovery_title: 'L’Hub è riparato',
    recovery_hint:
      'L’Hub esegue il sistema Linux 6.18 di questa versione, con le sue impostazioni. Un Hub la cui installazione o il cui ritorno è stato interrotto deve eseguire di nuovo quello strumento. La sua interfaccia web può impiegare un minuto a rispondere.',
    recovery_remote_title: 'Il telecomando è riparato',
    recovery_remote_hint:
      'Il telecomando funziona di nuovo con Harmony-NG, con le sue impostazioni.',
    title: 'Harmony-NG è installato',
    address: 'Indirizzo dell’Hub',
    open_web_ui: 'Apri l’interfaccia web',
    backup: 'Backup del firmware originale',
    backup_hint: 'Conservalo: serve a rimettere il firmware originale sull’Hub.',
    remote_hint:
      'Harmony-NG funziona anche sui telecomandi Harmony con schermo: installane uno ora, o più tardi dalla schermata iniziale.',
    remote_title: 'Telecomando pronto',
    remote_backup: 'Backup dei file originali del telecomando',
    remote_backup_hint: 'Conservalo: serve a rimettere i file originali sul telecomando.',
    another: 'Un altro telecomando',
    another_hint: 'Un altro telecomando: scollega questo, collega il successivo, poi installalo.',
    remote_ui: 'Interfaccia del telecomando (remote_ui)',
    paired: 'Associato all’Hub',
    unpaired: 'Non ancora associato a un Hub',
    unpaired_hint:
      'Sul telecomando apri Settings > System > RF Pairing & Link > Start Pairing to Hub, poi fai clic su Associa nell’app web dell’Hub (Impostazioni > Telecomandi) entro 30 secondi.',
    finish: 'Fine',
    no_rollback:
      'Il backup è stato saltato: senza, su questo Hub non si può tornare al firmware di Logitech.',
    no_rollback_remote:
      'Un backup è stato saltato: senza, non si può tornare al firmware originale di questo telecomando.',
  },
  remote: {
    open: 'Installa un telecomando',
    title: 'Collega il telecomando',
    intro:
      'Per Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home e Touch. Una volta collegato, l’installazione esegue i suoi passaggi uno dopo l’altro in questa finestra.',
    before: 'Prima di iniziare',
    unplug_hub: 'Scollega il cavo USB dell’Hub da questo computer',
    plug_remote:
      'Collega il telecomando con un cavo USB dati, alla porta inferiore (non alla base di ricarica)',
    steps: 'Passaggi',
    root_hint:
      'Un telecomando con il firmware originale, una volta: dà accesso a questo computer e salva i suoi file originali.',
    kernel6_hint:
      'Il sistema su cui gira l’interfaccia di Harmony-NG: da 10 a 40 minuti la prima volta, con il backup; aggiornato a ogni nuova versione.',
    deploy_hint: 'L’interfaccia del telecomando, aggiornata a ogni nuova versione.',
    next_remote:
      'Un altro telecomando: scollega questo, collega il successivo e ricomincia. A ogni nuova versione di Harmony-NG, reinstalla ogni telecomando: i passaggi già fatti vengono saltati.',
    no_answer:
      'Un telecomando configurato con una versione precedente potrebbe non rispondere una volta ricollegato: riavvialo con il cavo USB collegato, poi ricomincia.',
    guide: 'Guida dei telecomandi',
    start: 'Installa su questo telecomando',
    stopped: 'L’installazione del telecomando è stata interrotta.',
    plug_direct:
      'In una porta del computer stesso: un hub, una docking station o un monitor può rendere il backup molto lento',
  },
  recovery: {
    open: 'Ripara',
    title: 'Ripara un Hub in ripristino USB',
    intro:
      'Per un Hub con il ripristino via USB (U-Boot-NG) che non si avvia più. Il sistema Linux 6.18 di questa release viene riscritto; impostazioni, dispositivi e attività restano.',
    before: 'Prima di iniziare',
    enter:
      'Scollega l’Hub. Tieni premuto Pair mentre lo colleghi a questo computer con un cavo USB dati, finché la sua luce diventa ambra.',
    auto: 'Un Hub che continua a riavviarsi da solo entra da sé in ripristino USB dopo sette tentativi: la sua luce è ambra. Un Hub bloccato o scollegato no: usa Pair.',
    pro: 'Un Hub Pro 2400 si ripara via rete: collegalo a questa rete via Ethernet.',
    remote:
      'Un telecomando con schermo con ripristino via USB si ripara via USB: collegalo a questo computer e tieni premuti OK e Muto mentre si avvia, finché lo schermo mostra la banda fastboot. Un telecomando il cui sistema non si avvia la mostra da solo.',
    steps: 'Passaggi',
    kernel6_hint: 'Il kernel e il file system root di questa release.',
    verify_hint: 'L’Hub riavvia il suo sistema.',
    start: 'Ripara questo Hub',
    stopped: 'La riparazione è stata interrotta.',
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
  backup: {
    skip: 'Salta il backup',
    skip_hint_hub:
      'Solo per un Hub di cui hai già salvato il firmware originale. Il programma chiede conferma prima di proseguire senza backup.',
    skip_hint_remote:
      'Se su questo computer c’è già un backup completo del sistema di questo telecomando, il programma lo conserva. Se non c’è, chiede conferma prima di proseguire.',
  },
  diagnose: {
    help: 'Qualcosa non funziona?',
    hint: 'Controlla il collegamento con l’Hub e il telecomando, senza installare nulla',
    open: 'Diagnostica',
    title: 'Diagnostica',
    intro:
      'Controlla questo computer, e l’Hub e il telecomando che raggiunge. Su di essi non viene installato né modificato nulla.',
    computer: 'Questo computer',
    hub: 'Hub',
    remote: 'Telecomando',
    status_ok: 'OK',
    status_warn: 'Da controllare',
    status_fail: 'Problema',
    running: 'Controllo in corso… Con un collegamento lento può volerci un minuto.',
    again: 'Controlla di nuovo',
    export: 'Esporta rapporto',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Rapporto salvato in {path}',
    report_hint:
      'Il rapporto contiene questi risultati e il registro di debug, anche quello dell’ultima installazione. Non contiene password, ma nomina i tuoi Hub e i loro indirizzi di rete: leggilo prima di allegarlo a una segnalazione pubblica.',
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
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'Il client OpenSSH non è stato trovato ({missing})',
      ssh_key: 'Chiave SSH {name}',
      no_ssh_key:
        'Nessuna chiave SSH di Harmony-NG su questo computer: la prima installazione ne crea una',
      hub_no_usb: 'Nessun Hub su USB',
      hub_usb: 'Hub su USB',
      hub_usb_ng: 'Hub su USB, con Harmony-NG',
      hubs: 'In rete: {names}',
      no_hubs: 'Nessun Hub ha risposto in rete',
      remote_no_usb: 'Nessun telecomando su USB',
      remote_hid: 'Telecomando su USB, firmware originale {version}',
      remote_driver: 'Telecomando su USB, ma questo computer non ha il driver per la sua rete USB',
      remote_usb: 'Telecomando su USB, sulla sua rete USB',
      remote_address:
        'L’adattatore di rete USB ha solo l’indirizzo {ip}, che non raggiunge il telecomando',
      address: 'Adattatore di rete USB su {ip}',
      ssh_silent: '{ip} non risponde via SSH (firmware originale non ancora aperto, o in riavvio)',
      ssh_key_changed:
        'La chiave host SSH di {ip} è cambiata dall’ultima volta che questo computer l’ha vista',
      ssh_timeout:
        'L’accesso SSH a {ip} non ha avuto risposta in tempo: il dispositivo potrebbe essere occupato o in riavvio. Ripeti il controllo tra un minuto',
      ssh_refused: 'root non accede via SSH a {ip} con la chiave di questo computer',
      ssh: 'root accede via SSH a {ip}',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} MB liberi in {folder}',
      no_api: 'I servizi di Harmony-NG non rispondono sull’Hub',
      channel_update: 'Canale di aggiornamento {channel}: {version} è disponibile',
      channel: 'Canale di aggiornamento {channel}: aggiornato',
      plugins_stale: 'Plugin creati per un’altra piattaforma, che non si avviano: {names}',
      plugins: 'Plugin adatti a questo sistema: {count}',
      no_speed: 'Il test di velocità non ha avuto risposta',
      speed_slow:
        'Collegamento USB lento: {up} KB/s in invio, {down} KB/s in ricezione. Collega il cavo a una porta del computer stesso (non a un hub, una docking station o un monitor), oppure prova un altro cavo dati',
      speed: 'Collegamento: {up} KB/s in invio, {down} KB/s in ricezione',
    },
    detect: {
      recovery_searching: 'Ricerca di un Hub in ripristino USB, via USB e in rete',
      recovery_usb: 'Trovato un Hub in ripristino USB via USB ({version})',
      recovery_udp: 'Trovato un Hub Pro 2400 in ripristino a {address} ({version})',
      recovery_remote: 'Trovato un telecomando in ripristino via USB ({version})',
      looking: 'Ricerca dell’Hub',
      ssh_system: 'L’Hub a {ip} risponde via SSH (sistema Linux 6.18)',
      ssh_ng3: 'L’Hub a {ip} risponde via SSH (kernel originale, Harmony-NG 3.x)',
      ssh_rooted: 'L’Hub a {ip} risponde via SSH (firmware originale, già aperto)',
      lan: 'Hub in rete a {ip} (non ancora aperto)',
      usb: 'Hub via USB',
      usb_ng: 'Hub via USB con Harmony-NG; root non accede ancora via SSH a {ip}',
      searching: 'Ricerca degli Hub sulla rete',
      remote_looking: 'Ricerca del telecomando su USB',
      remote_ssh_stock: 'Il telecomando risponde via SSH (kernel originale, già aperto)',
      remote_ssh_system: 'Il telecomando risponde via SSH (sistema Linux 6.18)',
      remote_hid: '{model} su USB, firmware originale {version}',
      remote_http: 'Telecomando sulla sua rete USB con il firmware originale (non ancora aperto)',
      remote_network: 'Telecomando su USB; la sua rete USB non risponde ancora',
    },
    network: {
      remote_after_root: 'La rete USB del telecomando arriva una volta aperto',
      remote_up: 'Il telecomando risponde a {ip}',
      remote_waiting: 'In attesa della rete USB del telecomando',
      remote_driver: 'Windows ha bisogno del driver di rete USB del telecomando',
      remote_address:
        'Assegnazione di un indirizzo all’adattatore di rete USB del telecomando (Windows chiede i diritti di amministratore)',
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
      remote_rooting: 'Apertura del telecomando (accesso SSH, backup dei suoi file originali)',
    },
    backup: {
      ng3: 'L’Hub non ha più il firmware originale: Harmony-NG è installato',
      system: 'L’Hub non ha più il firmware originale: usa il sistema Linux 6.18',
      earlier: 'Fatto in precedenza: {path}',
      saving: 'Backup di /cache e /data',
      saved: 'Salvato e verificato: {path}',
      remote_system: 'Il telecomando usa già il sistema Linux 6.18',
      remote_saving: 'Backup di /data, /opt/luadraws e /etc del telecomando',
      skipped_none: 'Saltato: su questo computer non c’è nessun backup per tornare indietro',
    },
    kernel6: {
      recovery_writing: 'Scrittura del sistema Linux 6.18 di questa release',
      recovery_kernel: 'Scrittura del kernel',
      recovery_root: 'Scrittura del file system root',
      recovery_linux: 'Scrittura del kernel del telecomando',
      recovery_remote_done: 'Il kernel del telecomando è scritto',
      recovery_done: 'Il kernel e il file system root sono scritti',
      kept: 'L’Hub mantiene il suo sistema Linux 6.18',
      moved: 'L’Hub esegue il sistema Linux 6.18 (spostato da {old} a {new})',
      switching: 'Passaggio al sistema Linux 6.18',
      updating: 'Aggiornamento del sistema Linux 6.18',
      unchanged: 'L’Hub ha già questo kernel e questo file system root',
      done: 'L’Hub usa il sistema Linux 6.18',
      uboot_ng: 'L’Hub usa il sistema Linux 6.18, con il ripristino via USB (U-Boot-NG)',
      uboot_ng_refused:
        'L’Hub esegue il sistema Linux 6.18; il ripristino USB (U-Boot-NG) non è stato installato, non è stato scritto nulla',
      remote_kept: 'Il telecomando mantiene il suo sistema Linux 6.18',
      remote_preparing: 'Installazione di ciò che serve al passaggio sul kernel originale',
      remote_done: 'Il telecomando usa il sistema Linux 6.18',
      remote_unchanged: 'Il telecomando ha già questo kernel e questo file system root',
    },
    deploy: {
      deploying: 'Installazione di Harmony-NG',
      done: 'Harmony-NG installato',
    },
    verify: {
      recovery_starting: 'Avvio dell’Hub',
      recovery_done: 'L’Hub ha avviato il suo sistema',
      recovery_remote_starting: 'Avvio del telecomando',
      recovery_remote_done: 'Il telecomando ha avviato il suo sistema',
      checking: 'Verifica dei servizi e dell’interfaccia web',
      moved: 'L’Hub è passato da {old} a {new} dopo la distribuzione',
      done: 'I servizi funzionano e l’interfaccia web risponde',
      plugins: 'Aggiornamento dei plugin per questo sistema: {count}',
      done_plugins:
        'I servizi funzionano e l’interfaccia web risponde. Aggiorna questi plugin in Impostazioni, Plugin: {names}',
      done_plugins_unchecked:
        'I servizi funzionano e l’interfaccia web risponde. Non è stato possibile controllare i plugin: guarda in Impostazioni, Plugin.',
      remote_checking: 'Verifica che l’interfaccia del telecomando sia in funzione',
      remote_paired:
        'L’interfaccia del telecomando {version} è in funzione; il telecomando è associato a un Hub',
      remote_unpaired:
        'L’interfaccia del telecomando {version} è in funzione; il telecomando non è ancora associato a un Hub',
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
        'Il firmware non è il più recente. Scaricare e installare prima l’ultimo firmware ufficiale ({version})?',
      icons:
        '{file} non è stato trovato. Crearlo ora (circa 1350 icone di dispositivi e attività, da un backup di un telecomando su questo computer se c’è, altrimenti dal firmware del telecomando di Logitech)?',
      fallback_wifi_ssid:
        'Nome della rete Wi-Fi di riserva (lascialo vuoto per saltare, solo Ethernet)',
      fallback_wifi_password: 'Password della rete Wi-Fi di riserva (vuota per una rete aperta)',
      method_update: 'Aggiorna {name} a {address} via rete (Harmony-NG)',
      method_install: 'Installa su {name} a {address} (firmware originale)',
      remote_driver:
        'Installare ora il driver di rete USB del telecomando? Windows chiede i diritti di amministratore.',
      remote_switch:
        'Il telecomando si riavvia con il sistema Linux 6.18. Tienilo carico e collegato al cavo USB finché non torna (da 10 a 40 minuti con il backup). Continuare?',
    },
    error: {
      recovery_not_found: 'Nessun Hub in ripristino USB trovato entro {limit} s.',
      recovery_several: 'Trovati {count} Hub in ripristino USB.',
      recovery_images: 'Il sistema Linux 6.18 di questa release non è utilizzabile: {detail}',
      recovery_usb_access: 'Impossibile aprire l’Hub in ripristino USB: {detail}',
      recovery_not_hub:
        'Il dispositivo in modalità fastboot non è un Hub in ripristino USB ({version}): non è stato scritto nulla.',
      recovery_device: 'L’Hub in ripristino USB non risponde più: {detail}',
      recovery_write: 'Scrittura di {part} non riuscita: {detail}',
      recovery_no_start: 'L’Hub non ha avviato il suo sistema entro {limit} s.',
      recovery_remote_no_start: 'Il telecomando non ha avviato il suo sistema entro {limit} s.',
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
      remote_unknown_kernel:
        'Il dispositivo a {ip} usa il kernel {release}: non è un telecomando Harmony.',
      remote_tool_missing: '{tool} non è stato trovato accanto al programma di installazione.',
      remote_driver: 'La rete USB del telecomando non ha un driver su questo computer.',
      remote_no_ssh:
        'Il telecomando risponde via SSH, ma root non accede con la chiave di questo computer.',
      remote_address:
        'L’adattatore di rete USB del telecomando non ha un indirizzo sulla rete del telecomando.',
      remote_ssh_silent: 'Il telecomando c’è a {ip}, ma il suo SSH non risponde.',
      remote_no_answer: 'La rete USB del telecomando c’è, ma il telecomando non risponde a {ip}.',
      remote_usb_access: '{details}',
      remote_none: 'Nessun telecomando trovato su USB.',
      remote_root_failed:
        'L’apertura del telecomando si è fermata (stato di uscita {status}); vedi il log di debug.',
      remote_no_ssh_after_root: 'Il telecomando è stato aperto, ma root non accede via SSH a {ip}.',
      remote_backup_failed:
        'Nessun backup verificato del telecomando: non viene scritto altro su di esso.',
      remote_kernel6_required:
        'Questo Harmony-NG richiede il sistema Linux 6.18; il telecomando usa il kernel originale.',
      remote_deploy_failed:
        'L’installazione di Harmony-NG sul telecomando si è fermata (stato di uscita {status}); vedi il log di debug.',
      remote_kernel6_failed:
        'La scrittura del sistema Linux 6.18 sul telecomando si è fermata (stato di uscita {status}); vedi il log di debug.',
      remote_verify_ssh:
        'SSH al telecomando non riuscito: non è stato possibile controllare la sua interfaccia.',
      remote_verify_ui: 'L’interfaccia del telecomando (remote_ui) non è in funzione.',
      remote_verify_version: 'L’interfaccia del telecomando non è quella di questa versione.',
      remote_hub_on_usb: 'Su USB c’è un Harmony Hub, non un telecomando.',
    },
    hint: {
      recovery_not_found:
        'Tieni premuto Pair mentre colleghi l’Hub, finché la sua luce diventa ambra, poi ricomincia. Un Hub Pro 2400 deve essere su questa rete via Ethernet.',
      recovery_several: 'Collega solo l’Hub da riparare, poi ricomincia.',
      recovery_images: 'Usa il programma di installazione di una release completa di Harmony-NG.',
      recovery_usb_access:
        'Su Linux, installa la regola udev della release (tools/udev/60-harmony.rules), ricollega l’Hub, poi ricomincia.',
      recovery_not_hub:
        'Scollega gli altri dispositivi in modalità fastboot, come un telefono, e ricomincia.',
      recovery_device:
        'Lascia l’Hub collegato: resta in ripristino USB finché non viene scritto un sistema. Ricomincia; se la sua luce è spenta, tieni premuto Pair mentre lo colleghi.',
      recovery_write:
        'Lascia l’Hub collegato e ricomincia: resta in ripristino USB finché non viene scritto un sistema.',
      recovery_no_start:
        'Se la sua luce è ambra, è di nuovo in ripristino USB: ricomincia e invia il log esportato se succede di nuovo.',
      recovery_remote_no_start:
        'Se mostra il logo con la banda fastboot, è di nuovo in ripristino via USB: ricomincia e invia il log esportato se succede di nuovo.',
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
      remote_kernel_write:
        'Leggi le ultime righe del log di debug: se dicono che la scrittura del kernel non è riuscita, non riavviare il telecomando e riesegui subito l’installazione.',
      remote_resume:
        'Riesegui l’installazione: controlla il telecomando e salta i passaggi già fatti.',
      remote_driver:
        'Installa il driver (Windows chiede i diritti di amministratore), poi riesegui l’installazione.',
      remote_driver_manual:
        'Windows non è riuscito a installare da solo il driver della rete USB del telecomando. In Gestione dispositivi, fai clic destro sul telecomando (un dispositivo seriale USB o porta COM, o un dispositivo con un segnale di avviso), poi Aggiorna driver > Cerca i driver nel computer > Scegli da un elenco di driver disponibili nel computer > Schede di rete > Microsoft > Remote NDIS Compatible Device, e conferma. Se l’elenco non ha Schede di rete, usa Disco driver e apri C:\\Windows\\INF\\netrndis.inf. Poi riesegui l’installazione.',
      remote_no_ssh:
        'Esegui l’installazione sul computer che ha aperto questo telecomando: ha la sua chiave SSH.',
      remote_address_windows:
        'Riesegui l’installazione e consenti la modifica quando Windows chiede i diritti di amministratore: solo questo adattatore riceve un indirizzo.',
      remote_address_command:
        'Assegnagliene uno in un terminale, poi riesegui l’installazione: {command}',
      remote_ssh_silent:
        'Riavvia il telecomando con il cavo USB collegato, poi riesegui l’installazione: con il kernel originale, SSH via USB si avvia solo quando il telecomando si avvia con il cavo collegato.',
      remote_no_answer:
        'Riavvia il telecomando con il cavo USB collegato (un telecomando configurato con una versione precedente potrebbe non dare un indirizzo a questo computer fino ad allora), poi riesegui l’installazione.',
      remote_no_answer_windows:
        'Riavvia il telecomando con il cavo USB collegato (un telecomando configurato con una versione precedente potrebbe non dare un indirizzo a questo computer fino ad allora), poi riesegui l’installazione. Se continua a non rispondere, reinstalla il driver di rete USB del telecomando (tools/setup_remote_driver.ps1, come amministratore): dà un indirizzo all’adattatore.',
      remote_usb_access:
        'Dai a questo computer l’accesso al telecomando (su Linux, la regola udev della guida del telecomando), poi riesegui l’installazione.',
      remote_plug:
        'Collega il telecomando con un cavo USB dati alla porta in basso (non alla base di ricarica), accendilo, poi riesegui l’installazione.',
      remote_restart:
        'Riavvia il telecomando con il cavo USB collegato, poi riesegui l’installazione.',
      remote_hub_on_usb:
        'Scollega il cavo USB dell’Hub, collega il telecomando con un cavo USB dati alla porta in basso, poi riesegui l’installazione.',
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
      remote_timeout:
        '{tool} non ha finito il suo passaggio entro {seconds} s ed è stato terminato: il telecomando potrebbe essere installato a metà',
      remote_killed_half:
        '{tool} è stato terminato a metà del suo passaggio: il telecomando potrebbe essere installato a metà',
      uncut:
        'Non scollegare: questa parte non viene mai interrotta, un arresto attende la sua fine',
      uncut_ended: 'La parte che non viene mai interrotta è terminata',
    },
  },
};

export default it;

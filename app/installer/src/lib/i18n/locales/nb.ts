import type { InstallerCatalog } from './en';

const nb: InstallerCatalog = {
  start: {
    title: 'Installer Harmony-NG på en Hub',
    intro:
      'Harmony-NG erstatter programvaren på en Logitech Harmony Hub. Den opprinnelige fastvaren blir lagret og kontrollert før Harmony-NG installeres.',
    needs: 'Dette trenger du',
    need_link: 'En USB-datakabel, eller Huben på samme nettverk som denne datamaskinen',
    need_wifi: 'Navnet og passordet til Wi-Fi-nettverket Huben skal koble seg til',
    need_power: 'Huben koblet til strøm under hele installasjonen',
    python: 'Python {version} på denne datamaskinen',
    script: 'Installasjonsprogram: {path}',
    script_missing:
      'Fant ikke install_hub.py ved siden av denne appen. Velg den i tools-mappen i Harmony-NG-utgivelsen.',
    choose_script: 'Velg install_hub.py',
    picked:
      'Denne filen kjøres som et program på denne datamaskinen: velg den bare fra en Harmony-NG-utgivelse.',
    python_missing:
      'Python 3.13 eller nyere trengs og ble ikke funnet. Installer det fra python.org, og åpne denne appen på nytt.',
    python_too_old:
      'Python {version} er for gammel. Installer Python 3.13 eller nyere fra python.org, og åpne denne appen på nytt.',
    begin: 'Start',
    fresh: 'Brukt Hub: start uten enheter eller aktiviteter',
    fresh_hint:
      'Holder den forrige eierens Logitech-oppsett utenfor Harmony-NG. Velg dette før den første installasjonen: det kan ikke angres fra denne appen.',
    stopped: 'Installasjonen ble stoppet.',
    network: 'Huber på nettverket ditt',
    searching: 'Ser etter huber på nettverket ditt…',
    none_found: 'Ingen Hub svarte på nettverket ditt.',
    search_again: 'Søk igjen',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Opprinnelig fastvare · {address}',
    hub_stock_version: 'Opprinnelig fastvare {version} · {address}',
    update: 'Oppdater over nettverket',
    update_hub: 'Oppdater {name} over nettverket',
    install: 'Installer',
    install_hub: 'Installer Harmony-NG på {name}',
  },
  steps: {
    label: 'Installasjonstrinn',
    detect: 'Finn Huben',
    wifi: 'Wi-Fi',
    root: 'Åpne Huben',
    backup: 'Sikkerhetskopier den opprinnelige fastvaren',
    deploy: 'Installer Harmony-NG',
    kernel6: 'Linux 6.18-systemet',
    verify: 'Kontroller Huben',
  },
  status: {
    waiting: 'Venter',
    running: 'Pågår',
    percent: '{percent} %',
    done: 'Ferdig',
    skipped: 'Hoppet over',
    failed: 'Mislyktes',
  },
  run: {
    title: 'Installerer Harmony-NG',
    writing: 'Det skrives til Huben: la den være tilkoblet.',
    stopping:
      'Stopper. Trinnet som kjører, får opptil ett minutt til å rydde opp; skrivingen av Linux 6.18-systemet avbrytes aldri.',
    stopping_quit:
      'Stopper, så lukkes appen. Trinnet som kjører, får opptil ett minutt til å rydde opp; skrivingen av Linux 6.18-systemet avbrytes aldri.',
    stopping_kill:
      'Stopper. På Windows avsluttes trinnet som kjører, med en gang, uten å rydde opp; skrivingen av Linux 6.18-systemet avbrytes aldri.',
    stopping_quit_kill:
      'Stopper, så lukkes appen. På Windows avsluttes trinnet som kjører, med en gang, uten å rydde opp; skrivingen av Linux 6.18-systemet avbrytes aldri.',
  },
  prompt: {
    submit: 'Fortsett',
    yes: 'Ja',
    no: 'Nei',
    choose: 'Velg et alternativ.',
  },
  stop: {
    title: 'Stoppe installasjonen?',
    message:
      'Det skrives til Huben. Stopper du nå, kan den bli halvveis installert: start på nytt for å fullføre. Sikkerhetskopien av den opprinnelige fastvaren beholdes.',
    message_kill:
      'Huben skrives til. På Windows avslutter stopp trinnet som kjører, med en gang, uten å rydde opp: Huben kan bli stående halvveis installert, uten at Harmony-NG kjører, til du starter på nytt. Skrivingen av Linux 6.18-systemet avbrytes aldri. Sikkerhetskopien av den opprinnelige fastvaren beholdes.',
    confirm: 'Stopp',
    keep: 'Fortsett å installere',
  },
  done: {
    title: 'Harmony-NG er installert',
    address: 'Adressen til Huben',
    open_web_ui: 'Åpne nettgrensesnittet',
    backup: 'Sikkerhetskopi av den opprinnelige fastvaren',
    backup_hint: 'Ta vare på den: med den settes den opprinnelige fastvaren tilbake på Huben.',
    remote_hint:
      'Harmony-NG kjører også på Harmony-fjernkontrollene med skjerm: installer en nå, eller senere fra startskjermen.',
  },
  remote: {
    open: 'Installer en fjernkontroll',
    title: 'Installer Harmony-NG på en fjernkontroll',
    intro:
      'For Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home og Touch. Hvert trinn åpnes i et terminalvindu, der det stiller spørsmålene sine og viser fremdriften.',
    before: 'Før du begynner',
    unplug_hub: 'Koble Hubens USB-kabel fra denne datamaskinen',
    plug_remote:
      'Koble til fjernkontrollen med en USB-datakabel, i porten nederst (ikke ladestasjonen)',
    steps: 'Trinn',
    root: 'Åpne fjernkontrollen',
    root_hint:
      'Én gang per fjernkontroll: gir denne datamaskinen tilgang og tar vare på originalfilene.',
    kernel6: 'Linux 6.18-system',
    kernel6_hint:
      'Etter at fjernkontrollen er åpnet, og på nytt med hver nye Harmony-NG-versjon: omtrent 20 minutter med sikkerhetskopien. Harmony-NG-grensesnittet kjører på det.',
    deploy: 'Installer Harmony-NG',
    deploy_hint:
      'Installerer grensesnittet på fjernkontrollen. Kjør igjen med hver nye versjon, etter Linux 6.18-systemet.',
    run: 'Kjør',
    run_step: 'Kjør: {step}',
    next_remote:
      'En fjernkontroll til: koble fra denne, koble til den neste og kjør trinnene igjen.',
    no_answer:
      'En fjernkontroll som ble satt opp med en eldre versjon, svarer kanskje ikke når den kobles til igjen: start den på nytt med USB-kabelen tilkoblet, og kjør trinnet igjen.',
    opened: '{step} kjører i et terminalvindu: svar på spørsmålene der.',
    manual: 'Ingen terminalvindu kunne åpnes. Kjør disse kommandoene i en terminal:',
    manual_detail: 'Terminalen svarte: {detail}',
    command: 'Kommandoer som skal kjøres',
    close_terminal: 'Trinnet er ferdig. Trykk Enter for å lukke dette vinduet.',
    guide: 'Veiledning for fjernkontroller',
  },
  failed: {
    title: 'Installasjonen stoppet',
    step: 'Ved trinnet {step}',
    retry_hint: 'Prøv igjen kjører installasjonen på nytt.',
    invalid_line: 'Installasjonsprogrammet sendte en linje denne appen ikke kan lese.',
    unsupported_version:
      'Dette installasjonsprogrammet er nyere enn denne appen. Bruk appen fra samme Harmony-NG-utgivelse.',
    no_result: 'Installasjonsprogrammet stoppet uten å si hvordan installasjonen endte.',
  },
  hub: {
    address: 'Hub-adresse for neste kjøring: {address}',
    resume: 'Hvis Huben svarer på denne adressen, hoppes trinnene den allerede har, over.',
    forget: 'Glem denne adressen',
  },
  log: {
    title: 'Feilsøkingslogg',
    filter: 'Vis',
    filter_debug: 'Feilsøking',
    filter_info: 'Info',
    filter_warn: 'Advarsler',
    filter_error: 'Feil',
    level_debug: 'Feilsøking',
    level_info: 'Info',
    level_warn: 'Advarsel',
    level_error: 'Feil',
    copy: 'Kopier',
    copied: 'Linjene ble kopiert',
    copy_failed: 'Linjene kunne ikke kopieres.',
    export: 'Eksporter loggen',
    file: 'harmony-ng-installasjon.log',
    saved: 'Loggen ble lagret i {path}',
    save_failed: 'Loggen kunne ikke lagres: {error}',
    empty: 'Ingen linjer ennå.',
    shown: 'Viste oppføringer: {shown} av {total}',
  },
  errors: {
    python_missing: 'Fant ikke Python 3.13 eller nyere.',
    python_too_old:
      'Python {version} er for gammel: installasjonsprogrammet trenger 3.13 eller nyere.',
    script_missing: 'Fant ikke {path}.',
    busy: 'En installasjon pågår allerede.',
    spawn: 'Installasjonsprogrammet kunne ikke starte: {detail}',
    unknown: 'Noe gikk galt: {detail}',
  },
  script: {
    detect: {
      looking: 'Leter etter Huben',
      ssh_system: 'Huben på {ip} svarer over SSH (Linux 6.18-systemet)',
      ssh_ng3: 'Huben på {ip} svarer over SSH (opprinnelig kjerne, Harmony-NG 3.x)',
      ssh_rooted: 'Huben på {ip} svarer over SSH (opprinnelig fastvare, allerede åpnet)',
      lan: 'Hub på nettverket på {ip} (ikke åpnet ennå)',
      usb: 'Hub over USB',
      usb_ng: 'Hub over USB med Harmony-NG; root logger ikke inn over SSH på {ip} ennå',
      searching: 'Ser etter huber på nettverket',
    },
    wifi: {
      rooted: 'Huben er allerede åpnet',
      on_network: 'Huben er allerede på nettverket',
      harmony_ng: 'Harmony-NG kjører allerede på Huben',
      settings: 'Wi-Fi-innstillinger',
      kept: 'Huben beholder Wi-Fi-en sin (neste trinn sjekker at den er tilkoblet)',
      set: 'Neste trinn sender innstillingene for «{ssid}» over USB',
    },
    root: {
      ssh_works: 'Root-tilgang over SSH virker allerede',
      rooting: 'Åpner Huben (SSH-tilgang, sikkerhetskopi av den opprinnelige fastvaren)',
      usb_key: 'Installerer SSH-nøkkelen din over USB',
      done: 'Root-tilgang over SSH virker på {ip}',
    },
    backup: {
      ng3: 'Huben kjører ikke lenger den opprinnelige fastvaren: Harmony-NG er installert',
      system: 'Huben kjører ikke lenger den opprinnelige fastvaren: den kjører Linux 6.18-systemet',
      earlier: 'Tatt tidligere: {path}',
      saving: 'Sikkerhetskopierer /cache og /data',
      saved: 'Lagret og kontrollert: {path}',
    },
    kernel6: {
      kept: 'Huben beholder Linux 6.18-systemet sitt',
      switching: 'Bytter til Linux 6.18-systemet',
      updating: 'Oppdaterer Linux 6.18-systemet',
      unchanged: 'Huben har allerede denne kjernen og dette rotfilsystemet',
      done: 'Huben kjører Linux 6.18-systemet',
    },
    deploy: {
      deploying: 'Installerer Harmony-NG',
      done: 'Harmony-NG er installert',
    },
    verify: {
      checking: 'Sjekker tjenestene og nettgrensesnittet',
      done: 'Tjenestene kjører og nettgrensesnittet svarer',
    },
    prompt: {
      host_key:
        'SSH-vertsnøkkelen til {ip} er endret (Huben åpnet på nytt, tilbakestilt eller byttet ut?). Glemme den gamle nøkkelen og stole på den nye?',
      hub_ip: 'IP-adressen til Huben på nettverket ditt',
      method: 'Hvordan er Huben koblet til?',
      method_usb: 'USB-kabel (Harmony Hub)',
      method_lan: 'Bare nettverk (Harmony Pro 2400, eller en Hub som USB ikke ser)',
      wifi_setup:
        'Stille inn Wi-Fi-en til Huben nå? (Nei: den er allerede på 2,4 GHz-nettverket ditt)',
      wifi_ssid: 'Navnet på Wi-Fi-nettverket (2,4 GHz)',
      wifi_ssid_empty: 'Nettverksnavnet kan ikke være tomt. Navnet på Wi-Fi-nettverket (2,4 GHz)',
      wifi_password: 'Wi-Fi-passord for «{ssid}»',
      root_wifi_ssid: 'Navnet på Wi-Fi-nettverket (2,4 GHz)',
      root_wifi_password: 'Wi-Fi-passord for «{ssid}»',
      battery:
        'Får Huben strøm fra en kilde med batteri (powerbank, bærbar PC)? Et strømbrudd mens kjernen skrives, kan gjøre den ubrukelig.',
      battery_stock:
        'Får Huben strøm fra en kilde med batteri (powerbank, bærbar PC)? Et strømbrudd mens kjernen skrives, kan gjøre den ubrukelig. Alt i /cache slettes (Linux 6.18-systemet lager en ny; installasjonen legger deretter tilbake filene til Harmony-NG).',
      battery_old_layout:
        'Får Huben strøm fra en kilde med batteri (powerbank, bærbar PC)? Et strømbrudd mens kjernen skrives, kan gjøre den ubrukelig. Alt i /cache unntatt oppstartsflaggene slettes (installasjonen legger deretter tilbake filene til Harmony-NG).',
      firmware_update:
        'Fastvaren til Huben er ikke den nyeste. Laste ned og installere den nyeste offisielle fastvaren ({version}) først?',
      icons:
        '{file} ble ikke funnet. Lage den nå (omtrent 1350 ikoner for enheter og aktiviteter, fra en sikkerhetskopi av en fjernkontroll på denne datamaskinen hvis det finnes en, ellers fra Logitechs fastvare for fjernkontroller)?',
      fallback_wifi_ssid:
        'Navnet på reserve-Wi-Fi-nettverket (la det stå tomt for å hoppe over, bare Ethernet)',
      fallback_wifi_password: 'Passordet til reserve-Wi-Fi-nettverket (tomt for et åpent nettverk)',
      method_update: 'Oppdater {name} på {address} over nettverket (Harmony-NG)',
      method_install: 'Installer på {name} på {address} (opprinnelig fastvare)',
    },
    error: {
      host_key_changed: 'SSH-vertsnøkkelen til {ip} er endret.',
      unknown_kernel: '{ip} kjører kjernen {release}: ikke en Harmony Hub.',
      no_address: 'Ingen adresse til Huben ble oppgitt.',
      root_failed: 'Åpningen av Huben stoppet (avslutningskode {status}); se feilsøkingsloggen.',
      no_ssh: 'Huben ble åpnet, men root logger ikke inn over SSH på {ip}.',
      no_ssh_usb_key:
        'SSH-nøkkelen ble installert over USB, men root logger ikke inn over SSH på {ip}.',
      usb_network:
        'Huben på USB kjører Harmony-NG, men SSH svarer verken på USB-nettverket ({ip}) eller over Wi-Fi.',
      ssh_key: 'Ingen SSH-nøkkel å installere over USB: {error}',
      usb_key_failed:
        'Huben tok ikke imot noen SSH-nøkkel over USB (avslutningskode {status}); se feilsøkingsloggen.',
      backup_failed:
        'Ingen kontrollert sikkerhetskopi av den opprinnelige fastvaren: ingenting mer skrives til Huben.',
      kernel6_required:
        'Denne Harmony-NG trenger Linux 6.18-systemet; Huben kjører den opprinnelige kjernen.',
      kernel6_failed:
        'Skrivingen av Linux 6.18-systemet stoppet (avslutningskode {status}); se feilsøkingsloggen.',
      deploy_missing: 'deploy_hub.py ble ikke funnet ved siden av installasjonsprogrammet.',
      deploy_failed:
        'Installasjonen av Harmony-NG stoppet (avslutningskode {status}); se feilsøkingsloggen.',
      verify_ssh: 'SSH til {ip} mislyktes: tjenestene kunne ikke sjekkes.',
      verify_daemon: 'hub_daemon kjører ikke på Huben.',
      verify_web: 'Nettgrensesnittet svarer ikke på {ip}:{port}.',
      internal: 'Uventet feil: {error}',
      no_ssh_client: 'OpenSSH-klienten ble ikke funnet ({missing}).',
      known_hosts: 'Filen known_hosts til SSH kan ikke brukes: {problem}',
      cancelled: 'Avbrutt: ingenting mer ble gjort.',
      cancelled_stop: 'Avbrutt: {stop}.',
      interrupted: 'Avbrutt.',
      interrupted_stop: 'Avbrutt: {stop}.',
      interrupted_step: 'Avbrutt',
      ng_no_ssh:
        '{name} på {ip} kjører Harmony-NG, men root logger ikke inn over SSH fra denne datamaskinen.',
    },
    hint: {
      host_key_changed:
        'Sjekk at {ip} er Huben din, kjør deretter installasjonen på nytt og godta den nye nøkkelen.',
      check_address: 'Sjekk adressen til Huben.',
      enter_address: 'Skriv inn adressen til Huben.',
      root_failed: 'Rett årsaken som feilsøkingsloggen nevner, og kjør installasjonen på nytt.',
      no_ssh: 'Sjekk at {ip} er adressen til Huben, og kjør installasjonen på nytt.',
      usb_network:
        'Koble fra USB-kabelen, koble den til igjen og vent et minutt: denne datamaskinen må sette opp et nettverkskort for Huben (adresse 192.168.7.2). Kjør deretter installasjonen på nytt.',
      ssh_key: 'Rett nøkkelen som nevnes, og kjør installasjonen på nytt.',
      usb_key_failed:
        'Når feilsøkingsloggen sier at Huben allerede har en nøkkel, eller Huben kjører Harmony-NG 3.x (som ikke tar imot nøkler over USB), kopier nøkkelen Huben ble åpnet med (harmony_owner_-filene i .ssh-mappen på datamaskinen som åpnet den) til .ssh-mappen på denne datamaskinen, og kjør installasjonen på nytt.',
      backup_failed: 'Rett årsaken som feilsøkingsloggen nevner, og kjør installasjonen på nytt.',
      kernel6_required: 'Kjør installasjonen på nytt med Linux 6.18-systemet.',
      deploy_missing: 'Bruk installasjonsprogrammet fra en fullstendig utgivelsespakke.',
      verify_ssh: 'Vent til Huben er tilbake, og åpne deretter nettgrensesnittet i en nettleser.',
      verify_daemon: 'Se /tmp/harmony-init.log på Huben.',
      verify_web: 'Vent et minutt og åpne det i en nettleser; se /tmp/harmony-init.log på Huben.',
      kernel_write:
        'Les de siste linjene i feilsøkingsloggen: hvis de sier at skrivingen av kjernen mislyktes, må du ikke starte Huben på nytt, men kjøre installasjonen på nytt med en gang.',
      resume:
        'Kjør installasjonen på nytt: den sjekker Huben og hopper over trinnene som allerede er gjort.',
      run_again: 'Kjør installasjonen på nytt.',
      no_ssh_client:
        'Installer OpenSSH-klienten (Windows: Innstillinger > Valgfrie funksjoner > OpenSSH-klient), og kjør installasjonen på nytt.',
      known_hosts: 'Rett eieren av filen som nevnes.',
      ng_no_ssh:
        'Kjør installasjonen på datamaskinen som installerte Harmony-NG på denne Huben: den har SSH-nøkkelen til Huben. Hvis Huben nettopp har startet på nytt, vent et minutt og prøv igjen.',
    },
    stop: {
      killed: '{tool} ble avsluttet midt i trinnet sitt',
      killed_restarted:
        '{tool} ble avsluttet midt i trinnet sitt; tjenestene på Huben ble startet igjen',
      killed_not_restarted:
        '{tool} ble avsluttet midt i trinnet sitt; tjenestene på Huben kunne ikke startes igjen: kjør /data/harmony/init.sh start på {ip}',
      ended: '{tool} ble stoppet midt i trinnet sitt og fullførte det',
      timeout:
        '{tool} fullførte ikke trinnet sitt innen {seconds} s og ble avsluttet: Huben kan være halvveis installert',
      killed_half: '{tool} ble avsluttet midt i trinnet sitt: Huben kan være halvveis installert',
    },
  },
};

export default nb;

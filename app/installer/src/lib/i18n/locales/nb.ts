import type { InstallerCatalog } from './en';

const nb: InstallerCatalog = {
  start: {
    repair: 'En Hub som ikke starter lenger',
    repair_hint:
      'En Hub med USB-gjenoppretting (U-Boot-NG): skriv systemet på nytt, over USB eller, for en Hub Pro 2400, over nettverket.',
    title: 'Hva vil du installere?',
    intro:
      'Harmony-NG erstatter programvaren i Logitech Harmony Hub og i fjernkontrollene med skjerm. De opprinnelige filene tas vare på og kontrolleres før Harmony-NG installeres.',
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
    uboot_ng: 'Installer også USB-gjenoppretting (U-Boot-NG)',
    uboot_ng_hint:
      'Legger til en oppstartslaster som lar en Hub som ikke lenger starter, repareres over USB, uten seriekabel. Bare Harmony Hub, ikke Pro 2400. Valgfritt: Huben virker likt uten. Med den starter Pair holdt inne ved oppstart USB-gjenoppretting i stedet for tilbakestilling til fabrikkinnstillinger.',
    stopped: 'Installasjonen ble stoppet.',
    network: 'Huber på nettverket ditt',
    searching: 'Ser etter huber på nettverket ditt…',
    none_found: 'Ingen Hub svarte på nettverket ditt.',
    search_again: 'Søk igjen',
    address: 'Er ikke huben på listen? IP-adressen dens',
    address_hint: 'For en hub på et annet nettverk eller VLAN, som søket ikke når.',
    address_use: 'Bruk denne adressen',
    address_invalid: 'Skriv inn en IP-adresse som 192.168.1.20, eller et vertsnavn.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Opprinnelig fastvare · {address}',
    hub_stock_version: 'Opprinnelig fastvare {version} · {address}',
    update: 'Oppdater over nettverket',
    update_hub: 'Oppdater {name} over nettverket',
    install: 'Installer',
    install_hub: 'Installer Harmony-NG på {name}',
    usb: 'En Hub over USB',
    remote: 'En fjernkontroll',
    remote_hint:
      'En Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home eller Touch, også for en Hub som er installert før',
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
  steps_remote: {
    detect: 'Finn fjernkontrollen',
    root: 'Åpne fjernkontrollen',
    backup: 'Sikkerhetskopi av de opprinnelige filene',
    kernel6: 'Linux 6.18-system',
    deploy: 'Installer grensesnittet på fjernkontrollen',
    verify: 'Kontroller fjernkontrollen',
    network: 'USB-nettverk',
  },
  status: {
    waiting: 'Venter',
    running: 'Pågår',
    percent: '{percent} %',
    done: 'Ferdig',
    skipped: 'Hoppet over',
    failed: 'Mislyktes',
  },
  progress: {
    amount: '{done} av {total}',
    stalled: 'ingen data på {time}',
    left: 'omtrent {time} igjen',
    left_soon: 'mindre enn ett minutt igjen',
    waited: '{elapsed} av høyst {limit}',
  },
  run: {
    title_recovery: 'Huben repareres',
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
    writing_remote: 'Det skrives til fjernkontrollen: la den være koblet til USB-kabelen.',
    uncut: 'Linux 6.18-systemet skrives: la huben være tilkoblet. Denne delen avbrytes aldri.',
    uncut_remote:
      'Linux 6.18-systemet skrives: la fjernkontrollen være på USB-kabelen. Denne delen avbrytes aldri.',
    stopping_uncut:
      'Stopper så snart Linux 6.18-systemet er skrevet: la enheten være tilkoblet til da.',
    slow_link:
      'USB-forbindelsen er treg ({rate} KB/s): en sikkerhetskopi kan ta en time. Koble kabelen til en port på selve datamaskinen, ikke en hub, dokk eller skjerm, eller prøv en annen datakabel.',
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
    message_remote:
      'Det skrives til fjernkontrollen. Å stoppe nå kan la den være halvveis installert: start på nytt for å fullføre. Sikkerhetskopien av de opprinnelige filene beholdes.',
    message_kill_remote:
      'Det skrives til fjernkontrollen. På Windows avslutter stopp det pågående trinnet med en gang, uten å rydde opp: fjernkontrollen kan bli stående halvveis installert til du starter på nytt. Skrivingen av Linux 6.18-systemet avbrytes aldri. Sikkerhetskopien av de opprinnelige filene beholdes.',
    message_uncut:
      'Linux 6.18-systemet skrives. Avbrutt kan det hindre huben i å starte, så installasjonen stopper først når denne delen er ferdig, innen noen minutter. La huben være tilkoblet til da.',
    message_uncut_remote:
      'Linux 6.18-systemet skrives. Avbrutt kan det hindre fjernkontrollen i å starte, så installasjonen stopper først når denne delen er ferdig, innen noen minutter. La fjernkontrollen være på USB-kabelen til da.',
    confirm_uncut: 'Stopp etter denne delen',
  },
  done: {
    recovery_title: 'Huben er reparert',
    recovery_hint:
      'Huben kjører Linux 6.18-systemet i denne utgaven, med innstillingene sine. En Hub der installasjonen eller tilbakeføringen ble avbrutt, må kjøre det verktøyet på nytt. Webgrensesnittet kan bruke et minutt på å svare.',
    recovery_remote_title: 'Fjernkontrollen er reparert',
    recovery_remote_hint: 'Fjernkontrollen kjører Harmony-NG igjen, med innstillingene sine.',
    title: 'Harmony-NG er installert',
    address: 'Adressen til Huben',
    open_web_ui: 'Åpne nettgrensesnittet',
    backup: 'Sikkerhetskopi av den opprinnelige fastvaren',
    backup_hint: 'Ta vare på den: med den settes den opprinnelige fastvaren tilbake på Huben.',
    remote_hint:
      'Harmony-NG kjører også på Harmony-fjernkontrollene med skjerm: installer en nå, eller senere fra startskjermen.',
    remote_title: 'Fjernkontrollen er klar',
    remote_backup: 'Sikkerhetskopi av fjernkontrollens opprinnelige filer',
    remote_backup_hint:
      'Ta vare på den: med den settes de opprinnelige filene tilbake på fjernkontrollen.',
    another: 'En annen fjernkontroll',
    another_hint: 'En annen fjernkontroll: koble fra denne, koble til den neste og installer den.',
    remote_ui: 'Grensesnitt på fjernkontrollen (remote_ui)',
    paired: 'Paret med Huben',
    unpaired: 'Ikke paret med en Hub ennå',
    unpaired_hint:
      'Åpne Settings > System > RF Pairing & Link > Start Pairing to Hub på fjernkontrollen, og klikk så Par i nettappen til Huben (Innstillinger > Fjernkontroller) innen 30 sekunder.',
    finish: 'Fullfør',
    no_rollback:
      'Sikkerhetskopien ble hoppet over: uten den er det ingen vei tilbake til Logitechs fastvare på denne Huben.',
    no_rollback_remote:
      'En sikkerhetskopi ble hoppet over: uten den er det ingen vei tilbake til den originale fastvaren på denne fjernkontrollen.',
  },
  remote: {
    open: 'Installer en fjernkontroll',
    title: 'Koble til fjernkontrollen',
    intro:
      'For Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home og Touch. Når den er koblet til, kjører installasjonen trinnene etter hverandre i dette vinduet.',
    before: 'Før du begynner',
    unplug_hub: 'Koble Hubens USB-kabel fra denne datamaskinen',
    plug_remote:
      'Koble til fjernkontrollen med en USB-datakabel, i porten nederst (ikke ladestasjonen)',
    steps: 'Trinn',
    root_hint:
      'En fjernkontroll med opprinnelig fastvare, én gang: gir denne datamaskinen tilgang og tar vare på de opprinnelige filene.',
    kernel6_hint:
      'Systemet Harmony-NG-grensesnittet kjører på: 10 til 40 minutter første gang, med sikkerhetskopien; oppdateres med hver nye versjon.',
    deploy_hint: 'Grensesnittet på fjernkontrollen, oppdatert med hver nye versjon.',
    next_remote:
      'En annen fjernkontroll: koble fra denne, koble til den neste og start på nytt. Installer hver fjernkontroll på nytt med hver nye Harmony-NG-versjon: trinn den allerede har, hoppes over.',
    no_answer:
      'En fjernkontroll satt opp med en eldre versjon svarer kanskje ikke når den kobles til igjen: start den på nytt med USB-kabelen tilkoblet, og start så på nytt.',
    guide: 'Veiledning for fjernkontroller',
    start: 'Installer på denne fjernkontrollen',
    stopped: 'Installasjonen av fjernkontrollen ble stoppet.',
    plug_direct:
      'I en port på selve datamaskinen: en hub, dokk eller skjerm kan gjøre sikkerhetskopieringen svært treg',
  },
  recovery: {
    open: 'Reparer',
    title: 'Reparer en Hub i USB-gjenoppretting',
    intro:
      'For en Hub med USB-gjenoppretting (U-Boot-NG) som ikke starter lenger. Linux 6.18-systemet i denne utgivelsen skrives på nytt; innstillinger, enheter og aktiviteter blir værende.',
    before: 'Før du begynner',
    enter:
      'Koble fra Huben. Hold inne Pair mens du kobler den til denne datamaskinen med en USB-datakabel, til lampen blir gul.',
    auto: 'En Hub som stadig starter på nytt av seg selv, går i USB-gjenoppretting etter sju forsøk: lampen er gul. En Hub som henger eller ble koblet fra, gjør ikke det: bruk Pair.',
    pro: 'En Hub Pro 2400 repareres over nettverket: koble den til dette nettverket med Ethernet.',
    remote:
      'En fjernkontroll med skjerm og USB-gjenoppretting repareres over USB: koble den til denne datamaskinen og hold OK og Demp mens den starter, til skjermen viser fastboot-båndet. En fjernkontroll der systemet ikke starter, viser det av seg selv.',
    steps: 'Trinn',
    kernel6_hint: 'Kjernen og rotfilsystemet i denne utgivelsen.',
    verify_hint: 'Huben starter systemet sitt igjen.',
    start: 'Reparer denne Huben',
    stopped: 'Reparasjonen ble stoppet.',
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
  backup: {
    skip: 'Hopp over sikkerhetskopien',
    skip_hint_hub:
      'Bare for en Hub der du allerede har lagret den originale fastvaren. Installasjonsprogrammet spør før det går videre uten sikkerhetskopi.',
    skip_hint_remote:
      'Finnes det allerede en fullstendig sikkerhetskopi av systemet på denne fjernkontrollen på datamaskinen, brukes den. Hvis ikke, spør installasjonsprogrammet før det går videre.',
  },
  diagnose: {
    help: 'Er det noe som ikke virker?',
    hint: 'Kontroller veien til Huben og fjernkontrollen, uten å installere noe',
    open: 'Diagnostikk',
    title: 'Diagnostikk',
    intro:
      'Kontrollerer denne datamaskinen, og Huben og fjernkontrollen den når. Ingenting blir installert eller endret på dem.',
    computer: 'Denne datamaskinen',
    hub: 'Hub',
    remote: 'Fjernkontroll',
    status_ok: 'OK',
    status_warn: 'Se på dette',
    status_fail: 'Problem',
    running: 'Kontrollerer … Det kan ta et minutt når forbindelsen er treg.',
    again: 'Kontroller på nytt',
    export: 'Eksporter rapport',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Rapporten er lagret i {path}',
    report_hint:
      'Rapporten inneholder disse resultatene og feilsøkingsloggen, også den fra siste installasjon. Den har ingen passord, men navngir Hubene dine og nettverksadressene deres: les den før du legger den ved en offentlig sak.',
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
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'OpenSSH-klienten ble ikke funnet ({missing})',
      ssh_key: 'SSH-nøkkel {name}',
      no_ssh_key:
        'Ingen SSH-nøkkel for Harmony-NG på denne datamaskinen: den første installasjonen lager en',
      hub_no_usb: 'Ingen Hub på USB',
      hub_usb: 'Hub på USB',
      hub_usb_ng: 'Hub på USB, med Harmony-NG',
      hubs: 'På nettverket: {names}',
      no_hubs: 'Ingen Hub svarte på nettverket',
      remote_no_usb: 'Ingen fjernkontroll på USB',
      remote_hid: 'Fjernkontroll på USB, original fastvare {version}',
      remote_driver:
        'Fjernkontroll på USB, men denne datamaskinen mangler driveren for USB-nettverket',
      remote_usb: 'Fjernkontroll på USB, på USB-nettverket sitt',
      remote_address: 'USB-nettverkskortet har bare adressen {ip}, som ikke når fjernkontrollen',
      address: 'USB-nettverkskort på {ip}',
      ssh_silent:
        '{ip} svarer ikke på SSH (original fastvare ikke åpnet ennå, eller starter på nytt)',
      ssh_key_changed: 'SSH-vertsnøkkelen til {ip} er endret siden denne datamaskinen sist så den',
      ssh_timeout:
        'SSH-innloggingen på {ip} fikk ikke svar i tide: Enheten kan være opptatt eller starte på nytt. Sjekk igjen om et minutt',
      ssh_refused: 'root får ikke logget inn over SSH på {ip} med nøkkelen til denne datamaskinen',
      ssh: 'root logger inn over SSH på {ip}',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} MB ledig i {folder}',
      no_api: 'Tjenestene til Harmony-NG svarer ikke på Huben',
      channel_update: 'Oppdateringskanal {channel}: {version} er tilgjengelig',
      channel: 'Oppdateringskanal {channel}: oppdatert',
      plugins_stale: 'Programtillegg for en annen plattform, som ikke starter: {names}',
      plugins: 'Programtillegg som passer dette systemet: {count}',
      no_speed: 'Hastighetstesten fikk ikke svar',
      speed_slow:
        'Treg USB-forbindelse: {up} KB/s opp, {down} KB/s ned. Koble kabelen til en port på selve datamaskinen (ikke en hub, dokk eller skjerm), eller prøv en annen datakabel',
      speed: 'Forbindelse: {up} KB/s opp, {down} KB/s ned',
    },
    detect: {
      recovery_searching: 'Ser etter en Hub i USB-gjenoppretting, over USB og på nettverket',
      recovery_usb: 'Fant en Hub i USB-gjenoppretting over USB ({version})',
      recovery_udp: 'Fant en Hub Pro 2400 i gjenoppretting på {address} ({version})',
      recovery_remote: 'Fant en fjernkontroll i USB-gjenoppretting på USB ({version})',
      looking: 'Leter etter Huben',
      ssh_system: 'Huben på {ip} svarer over SSH (Linux 6.18-systemet)',
      ssh_ng3: 'Huben på {ip} svarer over SSH (opprinnelig kjerne, Harmony-NG 3.x)',
      ssh_rooted: 'Huben på {ip} svarer over SSH (opprinnelig fastvare, allerede åpnet)',
      lan: 'Hub på nettverket på {ip} (ikke åpnet ennå)',
      usb: 'Hub over USB',
      usb_ng: 'Hub over USB med Harmony-NG; root logger ikke inn over SSH på {ip} ennå',
      searching: 'Ser etter huber på nettverket',
      remote_looking: 'Ser etter fjernkontrollen på USB',
      remote_ssh_stock: 'Fjernkontrollen svarer over SSH (opprinnelig kjerne, allerede åpnet)',
      remote_ssh_system: 'Fjernkontrollen svarer over SSH (Linux 6.18-system)',
      remote_hid: '{model} på USB, opprinnelig fastvare {version}',
      remote_http:
        'Fjernkontroll på USB-nettverket sitt med opprinnelig fastvare (ikke åpnet ennå)',
      remote_network: 'Fjernkontroll på USB; USB-nettverket svarer ikke ennå',
    },
    network: {
      remote_after_root: 'USB-nettverket til fjernkontrollen kommer når den er åpnet',
      remote_up: 'Fjernkontrollen svarer på {ip}',
      remote_waiting: 'Venter på USB-nettverket til fjernkontrollen',
      remote_driver: 'Windows trenger USB-nettverksdriveren til fjernkontrollen',
      remote_address:
        'Gir USB-nettverksadapteren til fjernkontrollen en adresse (Windows ber om administratorrettigheter)',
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
      remote_rooting:
        'Åpner fjernkontrollen (SSH-tilgang, sikkerhetskopi av de opprinnelige filene)',
    },
    backup: {
      ng3: 'Huben kjører ikke lenger den opprinnelige fastvaren: Harmony-NG er installert',
      system: 'Huben kjører ikke lenger den opprinnelige fastvaren: den kjører Linux 6.18-systemet',
      earlier: 'Tatt tidligere: {path}',
      saving: 'Sikkerhetskopierer /cache og /data',
      saved: 'Lagret og kontrollert: {path}',
      remote_system: 'Fjernkontrollen kjører allerede Linux 6.18-systemet',
      remote_saving: 'Sikkerhetskopierer /data, /opt/luadraws og /etc på fjernkontrollen',
      skipped_none: 'Hoppet over: ingen sikkerhetskopi på denne datamaskinen å gå tilbake til',
    },
    kernel6: {
      recovery_writing: 'Skriver Linux 6.18-systemet i denne utgivelsen',
      recovery_kernel: 'Skriver kjernen',
      recovery_root: 'Skriver rotfilsystemet',
      recovery_linux: 'Skriver kjernen til fjernkontrollen',
      recovery_remote_done: 'Kjernen til fjernkontrollen er skrevet',
      recovery_done: 'Kjernen og rotfilsystemet er skrevet',
      kept: 'Huben beholder Linux 6.18-systemet sitt',
      moved: 'Huben kjører Linux 6.18-systemet (flyttet fra {old} til {new})',
      switching: 'Bytter til Linux 6.18-systemet',
      updating: 'Oppdaterer Linux 6.18-systemet',
      unchanged: 'Huben har allerede denne kjernen og dette rotfilsystemet',
      done: 'Huben kjører Linux 6.18-systemet',
      uboot_ng: 'Huben kjører Linux 6.18-systemet, med USB-gjenoppretting (U-Boot-NG)',
      uboot_ng_refused:
        'Huben kjører Linux 6.18-systemet; USB-gjenoppretting (U-Boot-NG) ble ikke installert, ingenting ble skrevet',
      remote_kept: 'Fjernkontrollen beholder Linux 6.18-systemet sitt',
      remote_preparing: 'Installerer det byttet trenger på den opprinnelige kjernen',
      remote_done: 'Fjernkontrollen kjører Linux 6.18-systemet',
      remote_unchanged: 'Fjernkontrollen har allerede denne kjernen og dette rotfilsystemet',
    },
    deploy: {
      deploying: 'Installerer Harmony-NG',
      done: 'Harmony-NG er installert',
    },
    verify: {
      recovery_starting: 'Starter Huben',
      recovery_done: 'Huben startet systemet sitt',
      recovery_remote_starting: 'Starter fjernkontrollen',
      recovery_remote_done: 'Fjernkontrollen startet systemet sitt',
      checking: 'Sjekker tjenestene og nettgrensesnittet',
      moved: 'Huben flyttet fra {old} til {new} etter installasjonen',
      done: 'Tjenestene kjører og nettgrensesnittet svarer',
      plugins: 'Oppdaterer utvidelser for dette systemet: {count}',
      done_plugins:
        'Tjenestene kjører og nettgrensesnittet svarer. Oppdater disse utvidelsene i Innstillinger, Utvidelser: {names}',
      done_plugins_unchecked:
        'Tjenestene kjører og nettgrensesnittet svarer. Utvidelsene kunne ikke kontrolleres: se i Innstillinger, Utvidelser.',
      remote_checking: 'Kontrollerer at grensesnittet på fjernkontrollen kjører',
      remote_paired:
        'Grensesnittet på fjernkontrollen {version} kjører; fjernkontrollen er paret med en Hub',
      remote_unpaired:
        'Grensesnittet på fjernkontrollen {version} kjører; fjernkontrollen er ikke paret med en Hub ennå',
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
        'Fastvaren er ikke den nyeste. Laste ned og installere den nyeste offisielle fastvaren ({version}) først?',
      icons:
        '{file} ble ikke funnet. Lage den nå (omtrent 1350 ikoner for enheter og aktiviteter, fra en sikkerhetskopi av en fjernkontroll på denne datamaskinen hvis det finnes en, ellers fra Logitechs fastvare for fjernkontroller)?',
      fallback_wifi_ssid:
        'Navnet på reserve-Wi-Fi-nettverket (la det stå tomt for å hoppe over, bare Ethernet)',
      fallback_wifi_password: 'Passordet til reserve-Wi-Fi-nettverket (tomt for et åpent nettverk)',
      method_update: 'Oppdater {name} på {address} over nettverket (Harmony-NG)',
      method_install: 'Installer på {name} på {address} (opprinnelig fastvare)',
      remote_driver:
        'Installere USB-nettverksdriveren for fjernkontrollen nå? Windows ber om administratorrettigheter.',
      remote_switch:
        'Fjernkontrollen starter på nytt med Linux 6.18-systemet. Hold den ladet og koblet til USB-kabelen til den er tilbake (10 til 40 minutter med sikkerhetskopien). Fortsette?',
    },
    error: {
      recovery_not_found: 'Fant ingen Hub i USB-gjenoppretting innen {limit} s.',
      recovery_several: 'Fant {count} Huber i USB-gjenoppretting.',
      recovery_images: 'Linux 6.18-systemet i denne utgivelsen kan ikke brukes: {detail}',
      recovery_usb_access: 'Huben i USB-gjenoppretting kan ikke åpnes: {detail}',
      recovery_not_hub:
        'Enheten i fastboot-modus er ikke en Hub i USB-gjenoppretting ({version}): ingenting ble skrevet.',
      recovery_device: 'Huben i USB-gjenoppretting sluttet å svare: {detail}',
      recovery_write: 'Skriving av {part} mislyktes: {detail}',
      recovery_no_start: 'Huben startet ikke systemet sitt innen {limit} s.',
      recovery_remote_no_start: 'Fjernkontrollen startet ikke systemet sitt innen {limit} s.',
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
      remote_unknown_kernel:
        'Enheten på {ip} kjører kjerne {release}: ikke en Harmony-fjernkontroll.',
      remote_tool_missing: '{tool} ble ikke funnet ved siden av installasjonsprogrammet.',
      remote_driver: 'USB-nettverket til fjernkontrollen har ingen driver på denne datamaskinen.',
      remote_no_ssh:
        'Fjernkontrollen svarer på SSH, men root logger ikke inn med nøkkelen til denne datamaskinen.',
      remote_address:
        'USB-nettverksadapteren til fjernkontrollen har ingen adresse på nettverket til fjernkontrollen.',
      remote_ssh_silent: 'Fjernkontrollen er der på {ip}, men SSH svarer ikke.',
      remote_no_answer:
        'USB-nettverket til fjernkontrollen er der, men fjernkontrollen svarer ikke på {ip}.',
      remote_usb_access: '{details}',
      remote_none: 'Ingen fjernkontroll ble funnet på USB.',
      remote_root_failed:
        'Åpningen av fjernkontrollen stoppet (avslutningsstatus {status}); se feilsøkingsloggen.',
      remote_no_ssh_after_root:
        'Fjernkontrollen ble åpnet, men root logger ikke inn over SSH på {ip}.',
      remote_backup_failed:
        'Ingen kontrollert sikkerhetskopi av fjernkontrollen: ingenting mer skrives til den.',
      remote_kernel6_required:
        'Denne Harmony-NG trenger Linux 6.18-systemet; fjernkontrollen kjører den opprinnelige kjernen.',
      remote_deploy_failed:
        'Installasjonen av Harmony-NG på fjernkontrollen stoppet (avslutningsstatus {status}); se feilsøkingsloggen.',
      remote_kernel6_failed:
        'Skrivingen av Linux 6.18-systemet til fjernkontrollen stoppet (avslutningsstatus {status}); se feilsøkingsloggen.',
      remote_verify_ssh:
        'SSH til fjernkontrollen mislyktes: grensesnittet kunne ikke kontrolleres.',
      remote_verify_ui: 'Grensesnittet på fjernkontrollen (remote_ui) kjører ikke.',
      remote_verify_version: 'Grensesnittet på fjernkontrollen er ikke det fra denne versjonen.',
      remote_hub_on_usb: 'En Harmony Hub er på USB, ikke en fjernkontroll.',
    },
    hint: {
      recovery_not_found:
        'Hold inne Pair mens du kobler til Huben, til lampen blir gul, og start på nytt. En Hub Pro 2400 må være på dette nettverket via Ethernet.',
      recovery_several: 'Koble til bare Huben som skal repareres, og start på nytt.',
      recovery_images: 'Bruk installasjonsprogrammet fra en komplett Harmony-NG-utgivelse.',
      recovery_usb_access:
        'På Linux: installer udev-regelen fra utgivelsen (tools/udev/60-harmony.rules), koble til Huben igjen og start på nytt.',
      recovery_not_hub:
        'Koble fra andre enheter i fastboot-modus, for eksempel en telefon, og start på nytt.',
      recovery_device:
        'La Huben være tilkoblet: den blir i USB-gjenoppretting til et system er skrevet. Start på nytt; er lampen av, hold inne Pair mens du kobler den til.',
      recovery_write:
        'La Huben være tilkoblet og start på nytt: den blir i USB-gjenoppretting til et system er skrevet.',
      recovery_no_start:
        'Er lampen gul, er den i USB-gjenoppretting igjen: start på nytt, og send den eksporterte loggen hvis det skjer igjen.',
      recovery_remote_no_start:
        'Hvis den viser logoen med fastboot-båndet, er den i USB-gjenoppretting igjen: start på nytt, og send den eksporterte loggen hvis det skjer igjen.',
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
      remote_kernel_write:
        'Les de siste linjene i feilsøkingsloggen: står det at skrivingen av kjernen mislyktes, ikke start fjernkontrollen på nytt, og kjør installasjonen igjen med en gang.',
      remote_resume:
        'Kjør installasjonen på nytt: den kontrollerer fjernkontrollen og hopper over trinnene som allerede er gjort.',
      remote_driver:
        'Installer driveren (Windows ber om administratorrettigheter), og kjør så installasjonen på nytt.',
      remote_driver_manual:
        'Windows klarte ikke å installere driveren for fjernkontrollens USB-nettverk selv. I Enhetsbehandling høyreklikker du fjernkontrollen (en seriell USB-enhet eller COM-port, eller en enhet med et varselsymbol), og velger Oppdater driver > Søk etter drivere på datamaskinen > La meg velge fra en liste over tilgjengelige drivere på datamaskinen > Nettverkskort > Microsoft > Remote NDIS Compatible Device, og bekrefter. Har listen ikke Nettverkskort, bruker du Har diskett og åpner C:\\Windows\\INF\\netrndis.inf. Kjør så installasjonen på nytt.',
      remote_no_ssh:
        'Kjør installasjonen på datamaskinen som åpnet denne fjernkontrollen: den har SSH-nøkkelen.',
      remote_address_windows:
        'Kjør installasjonen på nytt og tillat endringen når Windows ber om administratorrettigheter: bare denne adapteren får en adresse.',
      remote_address_command:
        'Gi den en adresse i en terminal, og kjør så installasjonen på nytt: {command}',
      remote_ssh_silent:
        'Start fjernkontrollen på nytt med USB-kabelen tilkoblet, og kjør så installasjonen på nytt: med den originale kjernen starter SSH over USB bare når fjernkontrollen starter med kabelen tilkoblet.',
      remote_no_answer:
        'Start fjernkontrollen på nytt med USB-kabelen tilkoblet (en fjernkontroll satt opp med en eldre versjon gir kanskje ikke denne datamaskinen en adresse før da), og kjør så installasjonen på nytt.',
      remote_no_answer_windows:
        'Start fjernkontrollen på nytt med USB-kabelen tilkoblet (en fjernkontroll satt opp med en eldre versjon gir kanskje ikke denne datamaskinen en adresse før da), og kjør så installasjonen på nytt. Svarer den fortsatt ikke, installer USB-nettverksdriveren til fjernkontrollen på nytt (tools/setup_remote_driver.ps1, som administrator): den gir adapteren en adresse.',
      remote_usb_access:
        'Gi denne datamaskinen tilgang til fjernkontrollen (på Linux udev-regelen i veiledningen for fjernkontrollen), og kjør så installasjonen på nytt.',
      remote_plug:
        'Koble til fjernkontrollen med en USB-datakabel i porten nederst (ikke ladestasjonen), slå den på, og kjør så installasjonen på nytt.',
      remote_restart:
        'Start fjernkontrollen på nytt med USB-kabelen tilkoblet, og kjør så installasjonen på nytt.',
      remote_hub_on_usb:
        'Koble fra USB-kabelen til Huben, koble til fjernkontrollen med en USB-datakabel i porten nederst, og kjør så installasjonen på nytt.',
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
      remote_timeout:
        '{tool} avsluttet ikke trinnet sitt innen {seconds} s og ble avsluttet: fjernkontrollen kan være halvveis installert',
      remote_killed_half:
        '{tool} ble avsluttet midt i trinnet sitt: fjernkontrollen kan være halvveis installert',
      uncut: 'Ikke koble fra: denne delen avbrytes aldri, en stopp venter til den er ferdig',
      uncut_ended: 'Delen som aldri avbrytes, er ferdig',
    },
  },
};

export default nb;

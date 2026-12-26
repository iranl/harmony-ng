import type { InstallerCatalog } from './en';

const nn: InstallerCatalog = {
  start: {
    repair: 'Ein Hub som ikkje startar lenger',
    repair_hint:
      'Ein Hub med USB-gjenoppretting (U-Boot-NG): skriv systemet på nytt, over USB eller, for ein Hub Pro 2400, over nettverket.',
    title: 'Kva vil du installere?',
    intro:
      'Harmony-NG erstattar programvara i Logitech Harmony Hub og i fjernkontrollane med skjerm. Dei opphavlege filene blir tekne vare på og kontrollerte før Harmony-NG blir installert.',
    need_link: 'Ein USB-datakabel, eller Huben på same nettverk som denne datamaskina',
    need_wifi: 'Namnet og passordet til Wi-Fi-nettverket Huben skal kople seg til',
    need_power: 'Huben kopla til straum under heile installasjonen',
    python: 'Python {version} på denne datamaskina',
    script: 'Installasjonsprogram: {path}',
    script_missing:
      'Fann ikkje install_hub.py ved sida av denne appen. Vel han i tools-mappa i Harmony-NG-utgåva.',
    choose_script: 'Vel install_hub.py',
    picked:
      'Denne fila køyrer som eit program på denne datamaskina: vel ho berre frå ei Harmony-NG-utgåve.',
    python_missing:
      'Python 3.13 eller nyare trengst og vart ikkje funne. Installer det frå python.org, og opne denne appen på nytt.',
    python_too_old:
      'Python {version} er for gammal. Installer Python 3.13 eller nyare frå python.org, og opne denne appen på nytt.',
    begin: 'Start',
    fresh: 'Bruka Hub: start utan einingar eller aktivitetar',
    fresh_hint:
      'Held den førre eigaren sitt Logitech-oppsett utanfor Harmony-NG. Vel dette før den første installasjonen: det kan ikkje angrast frå denne appen.',
    uboot_ng: 'Installer òg USB-gjenoppretting (U-Boot-NG)',
    uboot_ng_hint:
      'Legg til ein oppstartslastar som lèt ein Hub som ikkje lenger startar, verte reparert over USB, utan seriekabel. Berre Harmony Hub, ikkje Pro 2400. Valfritt: Huben verkar likt utan. Med den startar Pair halden inne ved oppstart USB-gjenoppretting i staden for tilbakestilling til fabrikkinnstillingar.',
    stopped: 'Installasjonen vart stoppa.',
    network: 'Huber på nettverket ditt',
    searching: 'Ser etter huber på nettverket ditt…',
    none_found: 'Ingen Hub svara på nettverket ditt.',
    search_again: 'Søk igjen',
    address: 'Er ikkje huben på lista? IP-adressa hans',
    address_hint: 'For ein hub på eit anna nettverk eller VLAN, som søket ikkje når.',
    address_use: 'Bruk denne adressa',
    address_invalid: 'Skriv inn ei IP-adresse som 192.168.1.20, eller eit vertsnamn.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Opphavleg fastvare · {address}',
    hub_stock_version: 'Opphavleg fastvare {version} · {address}',
    update: 'Oppdater over nettverket',
    update_hub: 'Oppdater {name} over nettverket',
    install: 'Installer',
    install_hub: 'Installer Harmony-NG på {name}',
    usb: 'Ein Hub over USB',
    remote: 'Ein fjernkontroll',
    remote_hint:
      'Ein Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home eller Touch, også for ein Hub som er installert før',
  },
  steps: {
    label: 'Installasjonssteg',
    detect: 'Finn Huben',
    wifi: 'Wi-Fi',
    root: 'Opne Huben',
    backup: 'Ta tryggingskopi av den opphavlege fastvara',
    deploy: 'Installer Harmony-NG',
    kernel6: 'Linux 6.18-systemet',
    verify: 'Kontroller Huben',
  },
  steps_remote: {
    detect: 'Finn fjernkontrollen',
    root: 'Opne fjernkontrollen',
    backup: 'Tryggingskopi av dei opphavlege filene',
    kernel6: 'Linux 6.18-system',
    deploy: 'Installer grensesnittet på fjernkontrollen',
    verify: 'Kontroller fjernkontrollen',
    network: 'USB-nettverk',
  },
  status: {
    waiting: 'Ventar',
    running: 'Pågår',
    percent: '{percent} %',
    done: 'Ferdig',
    skipped: 'Hoppa over',
    failed: 'Mislukkast',
  },
  progress: {
    amount: '{done} av {total}',
    stalled: 'ingen data på {time}',
    left: 'om lag {time} att',
    left_soon: 'mindre enn eitt minutt att',
    waited: '{elapsed} av høgst {limit}',
  },
  run: {
    title_recovery: 'Huben vert reparert',
    title: 'Installerer Harmony-NG',
    writing: 'Det blir skrive til Huben: la han vere tilkopla.',
    stopping:
      'Stoppar. Steget som køyrer, får opptil eitt minutt til å rydde opp; skrivinga av Linux 6.18-systemet blir aldri avbroten.',
    stopping_quit:
      'Stoppar, så blir appen lukka. Steget som køyrer, får opptil eitt minutt til å rydde opp; skrivinga av Linux 6.18-systemet blir aldri avbroten.',
    stopping_kill:
      'Stoppar. På Windows blir steget som køyrer, avslutta med ein gong, utan å rydde opp; skrivinga av Linux 6.18-systemet blir aldri avbroten.',
    stopping_quit_kill:
      'Stoppar, så blir appen lukka. På Windows blir steget som køyrer, avslutta med ein gong, utan å rydde opp; skrivinga av Linux 6.18-systemet blir aldri avbroten.',
    writing_remote: 'Det blir skrive til fjernkontrollen: la han vere kopla til USB-kabelen.',
    uncut:
      'Linux 6.18-systemet vert skrive: lat huben vere tilkopla. Denne delen vert aldri avbroten.',
    uncut_remote:
      'Linux 6.18-systemet vert skrive: lat fjernkontrollen vere på USB-kabelen. Denne delen vert aldri avbroten.',
    stopping_uncut:
      'Stoppar så snart Linux 6.18-systemet er skrive: lat eininga vere tilkopla til då.',
    slow_link:
      'USB-sambandet er tregt ({rate} KB/s): ein tryggingskopi kan ta ein time. Kople kabelen til ein port på sjølve datamaskina, ikkje ein hub, dokk eller skjerm, eller prøv ein annan datakabel.',
  },
  prompt: {
    submit: 'Hald fram',
    yes: 'Ja',
    no: 'Nei',
    choose: 'Vel eit alternativ.',
  },
  stop: {
    title: 'Stoppe installasjonen?',
    message:
      'Det blir skrive til Huben. Stoppar du no, kan han bli halvvegs installert: start på nytt for å fullføre. Tryggingskopien av den opphavlege fastvara blir halden på.',
    message_kill:
      'Huben blir skriven til. På Windows avsluttar stopp steget som køyrer, med ein gong, utan å rydde opp: Huben kan bli ståande halvvegs installert, utan at Harmony-NG køyrer, til du startar på nytt. Skrivinga av Linux 6.18-systemet blir aldri avbroten. Tryggleikskopien av den opphavlege fastvaren blir teken vare på.',
    confirm: 'Stopp',
    keep: 'Hald fram med å installere',
    message_remote:
      'Det blir skrive til fjernkontrollen. Å stoppe no kan la han vere halvvegs installert: start på nytt for å fullføre. Tryggingskopien av dei opphavlege filene blir halden på.',
    message_kill_remote:
      'Det blir skrive til fjernkontrollen. På Windows avsluttar stopp det pågåande steget med ein gong, utan å rydde opp: fjernkontrollen kan bli ståande halvvegs installert til du startar på nytt. Skrivinga av Linux 6.18-systemet blir aldri avbroten. Tryggingskopien av dei opphavlege filene blir halden på.',
    message_uncut:
      'Linux 6.18-systemet vert skrive. Avbrote kan det hindre huben i å starte, så installasjonen stoppar først når denne delen er ferdig, innan nokre minutt. Lat huben vere tilkopla til då.',
    message_uncut_remote:
      'Linux 6.18-systemet vert skrive. Avbrote kan det hindre fjernkontrollen i å starte, så installasjonen stoppar først når denne delen er ferdig, innan nokre minutt. Lat fjernkontrollen vere på USB-kabelen til då.',
    confirm_uncut: 'Stopp etter denne delen',
  },
  done: {
    recovery_title: 'Huben er reparert',
    recovery_hint:
      'Huben køyrer Linux 6.18-systemet i denne utgåva, med innstillingane sine. Ein Hub der installasjonen eller tilbakeføringa vart avbroten, må køyra det verktøyet på nytt. Nettgrensesnittet kan bruka eit minutt på å svara.',
    recovery_remote_title: 'Fjernkontrollen er reparert',
    recovery_remote_hint: 'Fjernkontrollen køyrer Harmony-NG igjen, med innstillingane sine.',
    title: 'Harmony-NG er installert',
    address: 'Adressa til Huben',
    open_web_ui: 'Opne nettgrensesnittet',
    backup: 'Tryggingskopi av den opphavlege fastvara',
    backup_hint: 'Ta vare på han: med han blir den opphavlege fastvara sett tilbake på Huben.',
    remote_hint:
      'Harmony-NG køyrer òg på Harmony-fjernkontrollane med skjerm: installer ein no, eller seinare frå startskjermen.',
    remote_title: 'Fjernkontrollen er klar',
    remote_backup: 'Tryggingskopi av dei opphavlege filene til fjernkontrollen',
    remote_backup_hint:
      'Ta vare på han: med han blir dei opphavlege filene sette tilbake på fjernkontrollen.',
    another: 'Ein annan fjernkontroll',
    another_hint: 'Ein annan fjernkontroll: kople frå denne, kople til den neste og installer han.',
    remote_ui: 'Grensesnitt på fjernkontrollen (remote_ui)',
    paired: 'Para med Huben',
    unpaired: 'Ikkje para med ein Hub enno',
    unpaired_hint:
      'Opne Settings > System > RF Pairing & Link > Start Pairing to Hub på fjernkontrollen, og klikk så Par i nettappen til Huben (Innstillingar > Fjernkontrollar) innan 30 sekund.',
    finish: 'Fullfør',
    no_rollback:
      'Tryggingskopien vart hoppa over: utan han er det ingen veg tilbake til Logitech si fastvare på denne Huben.',
    no_rollback_remote:
      'Ein tryggingskopi vart hoppa over: utan han er det ingen veg tilbake til den originale fastvara på denne fjernkontrollen.',
  },
  remote: {
    open: 'Installer ein fjernkontroll',
    title: 'Kople til fjernkontrollen',
    intro:
      'For Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home og Touch. Når han er kopla til, køyrer installasjonen stega etter kvarandre i dette vindauget.',
    before: 'Før du byrjar',
    unplug_hub: 'Kopla USB-kabelen til Huben frå denne datamaskina',
    plug_remote:
      'Kopla til fjernkontrollen med ein USB-datakabel, i porten nedst (ikkje ladestasjonen)',
    steps: 'Steg',
    root_hint:
      'Ein fjernkontroll med opphavleg fastvare, éin gong: gir denne datamaskina tilgang og tek vare på dei opphavlege filene.',
    kernel6_hint:
      'Systemet Harmony-NG-grensesnittet køyrer på: 10 til 40 minutt første gongen, med tryggingskopien; blir oppdatert med kvar ny versjon.',
    deploy_hint: 'Grensesnittet på fjernkontrollen, oppdatert med kvar ny versjon.',
    next_remote:
      'Ein annan fjernkontroll: kople frå denne, kople til den neste og start på nytt. Installer kvar fjernkontroll på nytt med kvar ny Harmony-NG-versjon: steg han alt har, blir hoppa over.',
    no_answer:
      'Ein fjernkontroll sett opp med ein eldre versjon svarar kanskje ikkje når han blir kopla til att: start han på nytt med USB-kabelen tilkopla, og start så på nytt.',
    guide: 'Rettleiing for fjernkontrollar',
    start: 'Installer på denne fjernkontrollen',
    stopped: 'Installasjonen av fjernkontrollen vart stoppa.',
    plug_direct:
      'I ein port på sjølve datamaskina: ein hub, dokk eller skjerm kan gjere tryggingskopieringa svært treg',
  },
  recovery: {
    open: 'Reparer',
    title: 'Reparer ein Hub i USB-gjenoppretting',
    intro:
      'For ein Hub med USB-gjenoppretting (U-Boot-NG) som ikkje startar lenger. Linux 6.18-systemet i denne utgåva vert skrive på nytt; innstillingar, einingar og aktivitetar vert verande.',
    before: 'Før du byrjar',
    enter:
      'Kopla frå Huben. Hald inne Pair medan du koplar han til denne datamaskina med ein USB-datakabel, til lampa vert gul.',
    auto: 'Ein Hub som stadig startar på nytt av seg sjølv, går i USB-gjenoppretting etter sju forsøk: lampa er gul. Ein Hub som heng eller vart kopla frå, gjer ikkje det: bruk Pair.',
    pro: 'Ein Hub Pro 2400 vert reparert over nettverket: kopla han til dette nettverket med Ethernet.',
    remote:
      'Ein fjernkontroll med skjerm og USB-gjenoppretting vert reparert over USB: kopla han til denne datamaskina og hald OK og Demp medan han startar, til skjermen viser fastboot-bandet. Ein fjernkontroll der systemet ikkje startar, viser det av seg sjølv.',
    steps: 'Steg',
    kernel6_hint: 'Kjernen og rotfilsystemet i denne utgåva.',
    verify_hint: 'Huben startar systemet sitt att.',
    start: 'Reparer denne Huben',
    stopped: 'Reparasjonen vart stoppa.',
  },
  failed: {
    title: 'Installasjonen stoppa',
    step: 'Ved steget {step}',
    retry_hint: 'Prøv igjen køyrer installasjonen på nytt.',
    invalid_line: 'Installasjonsprogrammet sende ei linje denne appen ikkje kan lese.',
    unsupported_version:
      'Dette installasjonsprogrammet er nyare enn denne appen. Bruk appen frå same Harmony-NG-utgåve.',
    no_result: 'Installasjonsprogrammet stoppa utan å seie korleis installasjonen enda.',
  },
  backup: {
    skip: 'Hopp over tryggingskopien',
    skip_hint_hub:
      'Berre for ein Hub der du alt har lagra den originale fastvara. Installasjonsprogrammet spør før det går vidare utan tryggingskopi.',
    skip_hint_remote:
      'Finst det alt ein fullstendig tryggingskopi av systemet på denne fjernkontrollen på datamaskina, blir han brukt. Om ikkje, spør installasjonsprogrammet før det går vidare.',
  },
  diagnose: {
    help: 'Er det noko som ikkje verkar?',
    hint: 'Kontroller vegen til Huben og fjernkontrollen, utan å installere noko',
    open: 'Diagnostikk',
    title: 'Diagnostikk',
    intro:
      'Kontrollerer denne datamaskina, og Huben og fjernkontrollen ho når. Ingenting blir installert eller endra på dei.',
    computer: 'Denne datamaskina',
    hub: 'Hub',
    remote: 'Fjernkontroll',
    status_ok: 'OK',
    status_warn: 'Sjå på dette',
    status_fail: 'Problem',
    running: 'Kontrollerer … Det kan ta eit minutt når sambandet er tregt.',
    again: 'Kontroller på nytt',
    export: 'Eksporter rapport',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Rapporten er lagra i {path}',
    report_hint:
      'Rapporten inneheld desse resultata og feilsøkingsloggen, også den frå siste installasjon. Han har ingen passord, men namngjev Hubane dine og nettverksadressene deira: les han før du legg han ved ei offentleg sak.',
  },
  hub: {
    address: 'Hub-adresse for neste køyring: {address}',
    resume: 'Viss Huben svarar på denne adressa, blir stega han allereie har, hoppa over.',
    forget: 'Gløym denne adressa',
  },
  log: {
    title: 'Feilsøkingslogg',
    filter: 'Vis',
    filter_debug: 'Feilsøking',
    filter_info: 'Info',
    filter_warn: 'Åtvaringar',
    filter_error: 'Feil',
    level_debug: 'Feilsøking',
    level_info: 'Info',
    level_warn: 'Åtvaring',
    level_error: 'Feil',
    copy: 'Kopier',
    copied: 'Linjene vart kopierte',
    copy_failed: 'Linjene kunne ikkje kopierast.',
    export: 'Eksporter loggen',
    file: 'harmony-ng-installasjon.log',
    saved: 'Loggen vart lagra i {path}',
    save_failed: 'Loggen kunne ikkje lagrast: {error}',
    empty: 'Ingen linjer enno.',
    shown: 'Viste oppføringar: {shown} av {total}',
  },
  errors: {
    python_missing: 'Fann ikkje Python 3.13 eller nyare.',
    python_too_old:
      'Python {version} er for gammal: installasjonsprogrammet treng 3.13 eller nyare.',
    script_missing: 'Fann ikkje {path}.',
    busy: 'Ein installasjon pågår allereie.',
    spawn: 'Installasjonsprogrammet kunne ikkje starte: {detail}',
    unknown: 'Noko gjekk gale: {detail}',
  },
  script: {
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'OpenSSH-klienten vart ikkje funnen ({missing})',
      ssh_key: 'SSH-nøkkel {name}',
      no_ssh_key:
        'Ingen SSH-nøkkel for Harmony-NG på denne datamaskina: den første installasjonen lagar ein',
      hub_no_usb: 'Ingen Hub på USB',
      hub_usb: 'Hub på USB',
      hub_usb_ng: 'Hub på USB, med Harmony-NG',
      hubs: 'På nettverket: {names}',
      no_hubs: 'Ingen Hub svara på nettverket',
      remote_no_usb: 'Ingen fjernkontroll på USB',
      remote_hid: 'Fjernkontroll på USB, original fastvare {version}',
      remote_driver:
        'Fjernkontroll på USB, men denne datamaskina manglar drivaren for USB-nettverket',
      remote_usb: 'Fjernkontroll på USB, på USB-nettverket sitt',
      remote_address: 'USB-nettverkskortet har berre adressa {ip}, som ikkje når fjernkontrollen',
      address: 'USB-nettverkskort på {ip}',
      ssh_silent:
        '{ip} svarar ikkje på SSH (original fastvare ikkje opna enno, eller startar på nytt)',
      ssh_key_changed: 'SSH-vertsnøkkelen til {ip} er endra sidan denne datamaskina sist såg han',
      ssh_timeout:
        'SSH-innlogginga på {ip} fekk ikkje svar i tide: Eininga kan vere oppteken eller starte på nytt. Sjekk igjen om eitt minutt',
      ssh_refused: 'root får ikkje logga inn over SSH på {ip} med nøkkelen til denne datamaskina',
      ssh: 'root loggar inn over SSH på {ip}',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} MB ledig i {folder}',
      no_api: 'Tenestene til Harmony-NG svarar ikkje på Huben',
      channel_update: 'Oppdateringskanal {channel}: {version} er tilgjengeleg',
      channel: 'Oppdateringskanal {channel}: oppdatert',
      plugins_stale: 'Programtillegg for ei anna plattform, som ikkje startar: {names}',
      plugins: 'Programtillegg som passar dette systemet: {count}',
      no_speed: 'Fartstesten fekk ikkje svar',
      speed_slow:
        'Tregt USB-samband: {up} KB/s opp, {down} KB/s ned. Kople kabelen til ein port på sjølve datamaskina (ikkje ein hub, dokk eller skjerm), eller prøv ein annan datakabel',
      speed: 'Samband: {up} KB/s opp, {down} KB/s ned',
    },
    detect: {
      recovery_searching: 'Ser etter ein Hub i USB-gjenoppretting, over USB og på nettverket',
      recovery_usb: 'Fann ein Hub i USB-gjenoppretting over USB ({version})',
      recovery_udp: 'Fann ein Hub Pro 2400 i gjenoppretting på {address} ({version})',
      recovery_remote: 'Fann ein fjernkontroll i USB-gjenoppretting på USB ({version})',
      looking: 'Leitar etter Huben',
      ssh_system: 'Huben på {ip} svarar over SSH (Linux 6.18-systemet)',
      ssh_ng3: 'Huben på {ip} svarar over SSH (opphavleg kjerne, Harmony-NG 3.x)',
      ssh_rooted: 'Huben på {ip} svarar over SSH (opphavleg fastvare, alt opna)',
      lan: 'Hub på nettverket på {ip} (ikkje opna enno)',
      usb: 'Hub over USB',
      usb_ng: 'Hub over USB med Harmony-NG; root loggar ikkje inn over SSH på {ip} enno',
      searching: 'Ser etter huber på nettverket',
      remote_looking: 'Ser etter fjernkontrollen på USB',
      remote_ssh_stock: 'Fjernkontrollen svarar over SSH (opphavleg kjerne, alt opna)',
      remote_ssh_system: 'Fjernkontrollen svarar over SSH (Linux 6.18-system)',
      remote_hid: '{model} på USB, opphavleg fastvare {version}',
      remote_http: 'Fjernkontroll på USB-nettverket sitt med opphavleg fastvare (ikkje opna enno)',
      remote_network: 'Fjernkontroll på USB; USB-nettverket svarar ikkje enno',
    },
    network: {
      remote_after_root: 'USB-nettverket til fjernkontrollen kjem når han er opna',
      remote_up: 'Fjernkontrollen svarar på {ip}',
      remote_waiting: 'Ventar på USB-nettverket til fjernkontrollen',
      remote_driver: 'Windows treng USB-nettverksdrivaren til fjernkontrollen',
      remote_address:
        'Gir USB-nettverksadapteren til fjernkontrollen ei adresse (Windows ber om administratorrettar)',
    },
    wifi: {
      rooted: 'Huben er alt opna',
      on_network: 'Huben er alt på nettverket',
      harmony_ng: 'Harmony-NG køyrer allereie på Huben',
      settings: 'Wi-Fi-innstillingar',
      kept: 'Huben held på Wi-Fi-en sin (neste steg sjekkar at han er tilkopla)',
      set: 'Neste steg sender innstillingane for «{ssid}» over USB',
    },
    root: {
      ssh_works: 'Root-tilgang over SSH verkar alt',
      rooting: 'Opnar Huben (SSH-tilgang, tryggingskopi av den opphavlege fastvara)',
      usb_key: 'Installerer SSH-nøkkelen din over USB',
      done: 'Root-tilgang over SSH verkar på {ip}',
      remote_rooting: 'Opnar fjernkontrollen (SSH-tilgang, tryggingskopi av dei opphavlege filene)',
    },
    backup: {
      ng3: 'Huben køyrer ikkje lenger den opphavlege fastvara: Harmony-NG er installert',
      system: 'Huben køyrer ikkje lenger den opphavlege fastvara: han køyrer Linux 6.18-systemet',
      earlier: 'Teken tidlegare: {path}',
      saving: 'Tek tryggingskopi av /cache og /data',
      saved: 'Lagra og kontrollert: {path}',
      remote_system: 'Fjernkontrollen køyrer alt Linux 6.18-systemet',
      remote_saving: 'Tek tryggingskopi av /data, /opt/luadraws og /etc på fjernkontrollen',
      skipped_none: 'Hoppa over: ingen tryggingskopi på denne datamaskina å gå tilbake til',
    },
    kernel6: {
      recovery_writing: 'Skriv Linux 6.18-systemet i denne utgåva',
      recovery_kernel: 'Skriv kjernen',
      recovery_root: 'Skriv rotfilsystemet',
      recovery_linux: 'Skriv kjernen til fjernkontrollen',
      recovery_remote_done: 'Kjernen til fjernkontrollen er skriven',
      recovery_done: 'Kjernen og rotfilsystemet er skrivne',
      kept: 'Huben held på Linux 6.18-systemet sitt',
      moved: 'Huben køyrer Linux 6.18-systemet (flytta frå {old} til {new})',
      switching: 'Byter til Linux 6.18-systemet',
      updating: 'Oppdaterer Linux 6.18-systemet',
      unchanged: 'Huben har alt denne kjernen og dette rotfilsystemet',
      done: 'Huben køyrer Linux 6.18-systemet',
      uboot_ng: 'Huben køyrer Linux 6.18-systemet, med USB-gjenoppretting (U-Boot-NG)',
      uboot_ng_refused:
        'Huben køyrer Linux 6.18-systemet; USB-gjenoppretting (U-Boot-NG) vart ikkje installert, ingenting vart skrive',
      remote_kept: 'Fjernkontrollen held på Linux 6.18-systemet sitt',
      remote_preparing: 'Installerer det bytet treng på den opphavlege kjernen',
      remote_done: 'Fjernkontrollen køyrer Linux 6.18-systemet',
      remote_unchanged: 'Fjernkontrollen har alt denne kjernen og dette rotfilsystemet',
    },
    deploy: {
      deploying: 'Installerer Harmony-NG',
      done: 'Harmony-NG er installert',
    },
    verify: {
      recovery_starting: 'Startar Huben',
      recovery_done: 'Huben starta systemet sitt',
      recovery_remote_starting: 'Startar fjernkontrollen',
      recovery_remote_done: 'Fjernkontrollen starta systemet sitt',
      checking: 'Sjekkar tenestene og nettgrensesnittet',
      moved: 'Huben flytta frå {old} til {new} etter installasjonen',
      done: 'Tenestene køyrer og nettgrensesnittet svarar',
      plugins: 'Oppdaterer utvidingar for dette systemet: {count}',
      done_plugins:
        'Tenestene køyrer og nettgrensesnittet svarar. Oppdater desse utvidingane i Innstillingar, Utvidingar: {names}',
      done_plugins_unchecked:
        'Tenestene køyrer og nettgrensesnittet svarar. Utvidingane kunne ikkje kontrollerast: sjå i Innstillingar, Utvidingar.',
      remote_checking: 'Kontrollerer at grensesnittet på fjernkontrollen køyrer',
      remote_paired:
        'Grensesnittet på fjernkontrollen {version} køyrer; fjernkontrollen er para med ein Hub',
      remote_unpaired:
        'Grensesnittet på fjernkontrollen {version} køyrer; fjernkontrollen er ikkje para med ein Hub enno',
    },
    prompt: {
      host_key:
        'SSH-vertsnøkkelen til {ip} er endra (Huben opna på nytt, tilbakestilt eller bytt ut?). Gløyme den gamle nøkkelen og stole på den nye?',
      hub_ip: 'IP-adressa til Huben på nettverket ditt',
      method: 'Korleis er Huben kopla til?',
      method_usb: 'USB-kabel (Harmony Hub)',
      method_lan: 'Berre nettverk (Harmony Pro 2400, eller ein Hub som USB ikkje ser)',
      wifi_setup: 'Stille inn Wi-Fi-en til Huben no? (Nei: han er alt på 2,4 GHz-nettverket ditt)',
      wifi_ssid: 'Namnet på Wi-Fi-nettverket (2,4 GHz)',
      wifi_ssid_empty: 'Nettverksnamnet kan ikkje vere tomt. Namnet på Wi-Fi-nettverket (2,4 GHz)',
      wifi_password: 'Wi-Fi-passord for «{ssid}»',
      root_wifi_ssid: 'Namnet på Wi-Fi-nettverket (2,4 GHz)',
      root_wifi_password: 'Wi-Fi-passord for «{ssid}»',
      battery:
        'Får Huben straum frå ei kjelde med batteri (powerbank, berbar PC)? Eit straumbrot medan kjernen blir skriven, kan gjere han ubrukeleg.',
      battery_stock:
        'Får Huben straum frå ei kjelde med batteri (powerbank, berbar PC)? Eit straumbrot medan kjernen blir skriven, kan gjere han ubrukeleg. Alt i /cache blir sletta (Linux 6.18-systemet lagar ein ny; installasjonen legg deretter tilbake filene til Harmony-NG).',
      battery_old_layout:
        'Får Huben straum frå ei kjelde med batteri (powerbank, berbar PC)? Eit straumbrot medan kjernen blir skriven, kan gjere han ubrukeleg. Alt i /cache unnateke oppstartsflagga blir sletta (installasjonen legg deretter tilbake filene til Harmony-NG).',
      firmware_update:
        'Fastvara er ikkje den nyaste. Laste ned og installere den nyaste offisielle fastvara ({version}) først?',
      icons:
        '{file} vart ikkje funnen. Lage han no (om lag 1350 ikon for einingar og aktivitetar, frå ein tryggingskopi av ein fjernkontroll på denne datamaskina viss det finst ein, elles frå fastvara til Logitech for fjernkontrollar)?',
      fallback_wifi_ssid:
        'Namnet på reserve-Wi-Fi-nettverket (la det stå tomt for å hoppe over, berre Ethernet)',
      fallback_wifi_password: 'Passordet til reserve-Wi-Fi-nettverket (tomt for eit ope nettverk)',
      method_update: 'Oppdater {name} på {address} over nettverket (Harmony-NG)',
      method_install: 'Installer på {name} på {address} (opphavleg fastvare)',
      remote_driver:
        'Installere USB-nettverksdrivaren for fjernkontrollen no? Windows ber om administratorrettar.',
      remote_switch:
        'Fjernkontrollen startar på nytt med Linux 6.18-systemet. Hald han lada og kopla til USB-kabelen til han er tilbake (10 til 40 minutt med tryggingskopien). Halde fram?',
    },
    error: {
      recovery_not_found: 'Fann ingen Hub i USB-gjenoppretting innan {limit} s.',
      recovery_several: 'Fann {count} Hubar i USB-gjenoppretting.',
      recovery_images: 'Linux 6.18-systemet i denne utgåva kan ikkje brukast: {detail}',
      recovery_usb_access: 'Huben i USB-gjenoppretting kan ikkje opnast: {detail}',
      recovery_not_hub:
        'Eininga i fastboot-modus er ikkje ein Hub i USB-gjenoppretting ({version}): ingenting vart skrive.',
      recovery_device: 'Huben i USB-gjenoppretting slutta å svara: {detail}',
      recovery_write: 'Skriving av {part} mislukkast: {detail}',
      recovery_no_start: 'Huben starta ikkje systemet sitt innan {limit} s.',
      recovery_remote_no_start: 'Fjernkontrollen starta ikkje systemet sitt innan {limit} s.',
      host_key_changed: 'SSH-vertsnøkkelen til {ip} er endra.',
      unknown_kernel: '{ip} køyrer kjernen {release}: ikkje ein Harmony Hub.',
      no_address: 'Inga adresse til Huben vart oppgitt.',
      root_failed: 'Opninga av Huben stoppa (avslutningskode {status}); sjå feilsøkingsloggen.',
      no_ssh: 'Huben vart opna, men root loggar ikkje inn over SSH på {ip}.',
      no_ssh_usb_key:
        'SSH-nøkkelen vart installert over USB, men root loggar ikkje inn over SSH på {ip}.',
      usb_network:
        'Huben på USB køyrer Harmony-NG, men SSH svarar verken på USB-nettverket ({ip}) eller over Wi-Fi.',
      ssh_key: 'Ingen SSH-nøkkel å installere over USB: {error}',
      usb_key_failed:
        'Huben tok ikkje imot nokon SSH-nøkkel over USB (avslutningskode {status}); sjå feilsøkingsloggen.',
      backup_failed:
        'Ingen kontrollert tryggingskopi av den opphavlege fastvara: ingenting meir blir skrive til Huben.',
      kernel6_required:
        'Denne Harmony-NG treng Linux 6.18-systemet; Huben køyrer den opphavlege kjernen.',
      kernel6_failed:
        'Skrivinga av Linux 6.18-systemet stoppa (avslutningskode {status}); sjå feilsøkingsloggen.',
      deploy_missing: 'deploy_hub.py vart ikkje funnen ved sida av installasjonsprogrammet.',
      deploy_failed:
        'Installasjonen av Harmony-NG stoppa (avslutningskode {status}); sjå feilsøkingsloggen.',
      verify_ssh: 'SSH til {ip} mislukkast: tenestene kunne ikkje sjekkast.',
      verify_daemon: 'hub_daemon køyrer ikkje på Huben.',
      verify_web: 'Nettgrensesnittet svarar ikkje på {ip}:{port}.',
      internal: 'Uventa feil: {error}',
      no_ssh_client: 'OpenSSH-klienten vart ikkje funnen ({missing}).',
      known_hosts: 'Fila known_hosts til SSH kan ikkje brukast: {problem}',
      cancelled: 'Avbrote: ingenting meir vart gjort.',
      cancelled_stop: 'Avbrote: {stop}.',
      interrupted: 'Avbrote.',
      interrupted_stop: 'Avbrote: {stop}.',
      interrupted_step: 'Avbrote',
      ng_no_ssh:
        '{name} på {ip} køyrer Harmony-NG, men root loggar ikkje inn over SSH frå denne datamaskina.',
      remote_unknown_kernel:
        'Eininga på {ip} køyrer kjerne {release}: ikkje ein Harmony-fjernkontroll.',
      remote_tool_missing: '{tool} vart ikkje funnen ved sida av installasjonsprogrammet.',
      remote_driver: 'USB-nettverket til fjernkontrollen har ingen drivar på denne datamaskina.',
      remote_no_ssh:
        'Fjernkontrollen svarar på SSH, men root loggar ikkje inn med nøkkelen til denne datamaskina.',
      remote_address:
        'USB-nettverksadapteren til fjernkontrollen har inga adresse på nettverket til fjernkontrollen.',
      remote_ssh_silent: 'Fjernkontrollen er der på {ip}, men SSH svarar ikkje.',
      remote_no_answer:
        'USB-nettverket til fjernkontrollen er der, men fjernkontrollen svarar ikkje på {ip}.',
      remote_usb_access: '{details}',
      remote_none: 'Ingen fjernkontroll vart funnen på USB.',
      remote_root_failed:
        'Opninga av fjernkontrollen stoppa (avslutningsstatus {status}); sjå feilsøkingsloggen.',
      remote_no_ssh_after_root:
        'Fjernkontrollen vart opna, men root loggar ikkje inn over SSH på {ip}.',
      remote_backup_failed:
        'Ingen kontrollert tryggingskopi av fjernkontrollen: ingenting meir blir skrive til han.',
      remote_kernel6_required:
        'Denne Harmony-NG treng Linux 6.18-systemet; fjernkontrollen køyrer den opphavlege kjernen.',
      remote_deploy_failed:
        'Installasjonen av Harmony-NG på fjernkontrollen stoppa (avslutningsstatus {status}); sjå feilsøkingsloggen.',
      remote_kernel6_failed:
        'Skrivinga av Linux 6.18-systemet til fjernkontrollen stoppa (avslutningsstatus {status}); sjå feilsøkingsloggen.',
      remote_verify_ssh:
        'SSH til fjernkontrollen mislukkast: grensesnittet kunne ikkje kontrollerast.',
      remote_verify_ui: 'Grensesnittet på fjernkontrollen (remote_ui) køyrer ikkje.',
      remote_verify_version: 'Grensesnittet på fjernkontrollen er ikkje det frå denne versjonen.',
      remote_hub_on_usb: 'Ein Harmony Hub er på USB, ikkje ein fjernkontroll.',
    },
    hint: {
      recovery_not_found:
        'Hald inne Pair medan du koplar til Huben, til lampa vert gul, og start på nytt. Ein Hub Pro 2400 må vera på dette nettverket via Ethernet.',
      recovery_several: 'Kopla til berre Huben som skal reparerast, og start på nytt.',
      recovery_images: 'Bruk installasjonsprogrammet frå ei komplett Harmony-NG-utgåve.',
      recovery_usb_access:
        'På Linux: installer udev-regelen frå utgåva (tools/udev/60-harmony.rules), kopla til Huben att og start på nytt.',
      recovery_not_hub:
        'Kopla frå andre einingar i fastboot-modus, til dømes ein telefon, og start på nytt.',
      recovery_device:
        'La Huben vera tilkopla: han vert verande i USB-gjenoppretting til eit system er skrive. Start på nytt; er lampa av, hald inne Pair medan du koplar han til.',
      recovery_write:
        'La Huben vera tilkopla og start på nytt: han vert verande i USB-gjenoppretting til eit system er skrive.',
      recovery_no_start:
        'Er lampa gul, er han i USB-gjenoppretting att: start på nytt, og send den eksporterte loggen om det skjer att.',
      recovery_remote_no_start:
        'Viser han logoen med fastboot-bandet, er han i USB-gjenoppretting igjen: start på nytt, og send den eksporterte loggen viss det skjer igjen.',
      host_key_changed:
        'Sjekk at {ip} er Huben din, køyr deretter installasjonen på nytt og godta den nye nøkkelen.',
      check_address: 'Sjekk adressa til Huben.',
      enter_address: 'Skriv inn adressa til Huben.',
      root_failed: 'Rett årsaka som feilsøkingsloggen nemner, og køyr installasjonen på nytt.',
      no_ssh: 'Sjekk at {ip} er adressa til Huben, og køyr installasjonen på nytt.',
      usb_network:
        'Kopla frå USB-kabelen, kopla han til att og vent eit minutt: denne datamaskina må setje opp eit nettverkskort for Huben (adresse 192.168.7.2). Køyr deretter installasjonen på nytt.',
      ssh_key: 'Rett nøkkelen som vert nemnd, og køyr installasjonen på nytt.',
      usb_key_failed:
        'Når feilsøkingsloggen seier at Huben allereie har ein nøkkel, eller Huben køyrer Harmony-NG 3.x (som ikkje tek imot nøklar over USB), kopier nøkkelen Huben vart opna med (harmony_owner_-filene i .ssh-mappa på datamaskina som opna han) til .ssh-mappa på denne datamaskina, og køyr installasjonen på nytt.',
      backup_failed: 'Rett årsaka som feilsøkingsloggen nemner, og køyr installasjonen på nytt.',
      kernel6_required: 'Køyr installasjonen på nytt med Linux 6.18-systemet.',
      deploy_missing: 'Bruk installasjonsprogrammet frå ein fullstendig utgivingspakke.',
      verify_ssh: 'Vent til Huben er tilbake, og opne deretter nettgrensesnittet i ein nettlesar.',
      verify_daemon: 'Sjå /tmp/harmony-init.log på Huben.',
      verify_web:
        'Vent eitt minutt og opne det i ein nettlesar; sjå /tmp/harmony-init.log på Huben.',
      kernel_write:
        'Les dei siste linjene i feilsøkingsloggen: viss dei seier at skrivinga av kjernen mislukkast, må du ikkje starte Huben på nytt, men køyre installasjonen på nytt med ein gong.',
      resume:
        'Køyr installasjonen på nytt: han sjekkar Huben og hoppar over stega som alt er gjorde.',
      run_again: 'Køyr installasjonen på nytt.',
      no_ssh_client:
        'Installer OpenSSH-klienten (Windows: Innstillingar > Valfrie funksjonar > OpenSSH-klient), og køyr installasjonen på nytt.',
      known_hosts: 'Rett eigaren av fila som blir nemnd.',
      ng_no_ssh:
        'Køyr installasjonen på datamaskina som installerte Harmony-NG på denne Huben: ho har SSH-nøkkelen til Huben. Viss Huben nettopp har starta på nytt, vent eit minutt og prøv igjen.',
      remote_kernel_write:
        'Les dei siste linjene i feilsøkingsloggen: står det at skrivinga av kjernen mislukkast, ikkje start fjernkontrollen på nytt, og køyr installasjonen att med ein gong.',
      remote_resume:
        'Køyr installasjonen på nytt: han kontrollerer fjernkontrollen og hoppar over stega som alt er gjorde.',
      remote_driver:
        'Installer drivaren (Windows ber om administratorrettar), og køyr så installasjonen på nytt.',
      remote_driver_manual:
        'Windows klarte ikkje å installere drivaren for USB-nettverket til fjernkontrollen sjølv. I Einingshandsaming høgreklikkar du fjernkontrollen (ei seriell USB-eining eller COM-port, eller ei eining med eit varselsymbol), og vel Oppdater drivar > Søk etter drivarar på datamaskina > La meg velje frå ei liste over tilgjengelege drivarar på datamaskina > Nettverkskort > Microsoft > Remote NDIS Compatible Device, og stadfestar. Har lista ikkje Nettverkskort, brukar du Har diskett og opnar C:\\Windows\\INF\\netrndis.inf. Køyr så installasjonen på nytt.',
      remote_no_ssh:
        'Køyr installasjonen på datamaskina som opna denne fjernkontrollen: ho har SSH-nøkkelen.',
      remote_address_windows:
        'Køyr installasjonen på nytt og tillat endringa når Windows ber om administratorrettar: berre denne adapteren får ei adresse.',
      remote_address_command:
        'Gi han ei adresse i ein terminal, og køyr så installasjonen på nytt: {command}',
      remote_ssh_silent:
        'Start fjernkontrollen på nytt med USB-kabelen tilkopla, og køyr så installasjonen på nytt: med den originale kjernen startar SSH over USB berre når fjernkontrollen startar med kabelen tilkopla.',
      remote_no_answer:
        'Start fjernkontrollen på nytt med USB-kabelen tilkopla (ein fjernkontroll sett opp med ein eldre versjon gir kanskje ikkje denne datamaskina ei adresse før då), og køyr så installasjonen på nytt.',
      remote_no_answer_windows:
        'Start fjernkontrollen på nytt med USB-kabelen tilkopla (ein fjernkontroll sett opp med ein eldre versjon gir kanskje ikkje denne datamaskina ei adresse før då), og køyr så installasjonen på nytt. Svarar han framleis ikkje, installer USB-nettverksdrivaren til fjernkontrollen på nytt (tools/setup_remote_driver.ps1, som administrator): han gir adapteren ei adresse.',
      remote_usb_access:
        'Gi denne datamaskina tilgang til fjernkontrollen (på Linux udev-regelen i rettleiinga for fjernkontrollen), og køyr så installasjonen på nytt.',
      remote_plug:
        'Kople til fjernkontrollen med ein USB-datakabel i porten nedst (ikkje ladestasjonen), slå han på, og køyr så installasjonen på nytt.',
      remote_restart:
        'Start fjernkontrollen på nytt med USB-kabelen tilkopla, og køyr så installasjonen på nytt.',
      remote_hub_on_usb:
        'Kople frå USB-kabelen til Huben, kople til fjernkontrollen med ein USB-datakabel i porten nedst, og køyr så installasjonen på nytt.',
    },
    stop: {
      killed: '{tool} vart avslutta midt i steget sitt',
      killed_restarted:
        '{tool} vart avslutta midt i steget sitt; tenestene på Huben vart starta igjen',
      killed_not_restarted:
        '{tool} vart avslutta midt i steget sitt; tenestene på Huben kunne ikkje startast igjen: køyr /data/harmony/init.sh start på {ip}',
      ended: '{tool} vart stoppa midt i steget sitt og fullførte det',
      timeout:
        '{tool} fullførte ikkje steget sitt innan {seconds} s og vart avslutta: Huben kan vere halvvegs installert',
      killed_half: '{tool} vart avslutta midt i steget sitt: Huben kan vere halvvegs installert',
      remote_timeout:
        '{tool} avslutta ikkje steget sitt innan {seconds} s og vart avslutta: fjernkontrollen kan vere halvvegs installert',
      remote_killed_half:
        '{tool} vart avslutta midt i steget sitt: fjernkontrollen kan vere halvvegs installert',
      uncut: 'Ikkje kopla frå: denne delen vert aldri avbroten, ein stopp ventar til han er ferdig',
      uncut_ended: 'Delen som aldri vert avbroten, er ferdig',
    },
  },
};

export default nn;

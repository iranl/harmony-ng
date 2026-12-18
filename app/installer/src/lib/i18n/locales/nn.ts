import type { InstallerCatalog } from './en';

const nn: InstallerCatalog = {
  start: {
    title: 'Installer Harmony-NG på ein Hub',
    intro:
      'Harmony-NG erstattar programvara på ein Logitech Harmony Hub. Den opphavlege fastvara blir lagra og kontrollert før Harmony-NG blir installert.',
    needs: 'Dette treng du',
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
    stopped: 'Installasjonen vart stoppa.',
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
  status: {
    waiting: 'Ventar',
    running: 'Pågår',
    percent: '{percent} %',
    done: 'Ferdig',
    skipped: 'Hoppa over',
    failed: 'Mislukkast',
  },
  run: {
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
  },
  done: {
    title: 'Harmony-NG er installert',
    address: 'Adressa til Huben',
    open_web_ui: 'Opne nettgrensesnittet',
    backup: 'Tryggingskopi av den opphavlege fastvara',
    backup_hint: 'Ta vare på han: med han blir den opphavlege fastvara sett tilbake på Huben.',
    remote_hint:
      'Harmony-NG køyrer òg på Harmony-fjernkontrollane med skjerm: installer ein no, eller seinare frå startskjermen.',
  },
  remote: {
    open: 'Installer ein fjernkontroll',
    title: 'Installer Harmony-NG på ein fjernkontroll',
    intro:
      'For Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home og Touch. Kvart steg opnar seg i eit terminalvindauge, der det stiller spørsmåla sine og viser framdrifta.',
    before: 'Før du byrjar',
    unplug_hub: 'Kopla USB-kabelen til Huben frå denne datamaskina',
    plug_remote:
      'Kopla til fjernkontrollen med ein USB-datakabel, i porten nedst (ikkje ladestasjonen)',
    steps: 'Steg',
    root: 'Opne fjernkontrollen',
    root_hint:
      'Éin gong per fjernkontroll: gjev denne datamaskina tilgang og tek vare på originalfilene.',
    kernel6: 'Linux 6.18-system',
    kernel6_hint:
      'Éin gong per fjernkontroll, etter at han er opna: om lag 20 minutt med tryggleikskopien. Harmony-NG-grensesnittet køyrer på det.',
    deploy: 'Installer Harmony-NG',
    deploy_hint: 'Installerer grensesnittet på fjernkontrollen. Køyr på nytt for å oppdatera.',
    run: 'Køyr',
    run_step: 'Køyr: {step}',
    next_remote:
      'Ein fjernkontroll til: kopla frå denne, kopla til den neste og køyr stega på nytt.',
    opened: '{step} køyrer i eit terminalvindauge: svar på spørsmåla der.',
    manual: 'Ingen terminalvindauge kunne opnast. Køyr desse kommandoane i ein terminal:',
    manual_detail: 'Terminalen svarte: {detail}',
    command: 'Kommandoar som skal køyrast',
    close_terminal: 'Steget er ferdig. Trykk Enter for å lukka dette vindauget.',
    guide: 'Rettleiing for fjernkontrollar',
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
};

export default nn;

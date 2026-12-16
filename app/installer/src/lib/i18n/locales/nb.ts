import type { InstallerCatalog } from './en';

const nb: InstallerCatalog = {
  start: {
    title: 'Installer Harmony-NG på en Hub',
    intro:
      'Harmony-NG erstatter programvaren på en Logitech Harmony Hub. Den opprinnelige fastvaren blir lagret og kontrollert før noe skrives til Huben.',
    needs: 'Dette trenger du',
    need_link: 'En USB-datakabel, eller Huben på samme nettverk som denne datamaskinen',
    need_wifi: 'Navnet og passordet til Wi-Fi-nettverket Huben skal koble seg til',
    need_power: 'Huben koblet til strøm under hele installasjonen',
    python: 'Python {version} på denne datamaskinen',
    script: 'Installasjonsprogram: {path}',
    script_missing:
      'Fant ikke install_hub.py ved siden av denne appen. Velg den i tools-mappen i Harmony-NG-utgivelsen.',
    choose_script: 'Velg install_hub.py',
    python_missing:
      'Python 3.13 eller nyere trengs og ble ikke funnet. Installer det fra python.org, og åpne denne appen på nytt.',
    python_too_old:
      'Python {version} er for gammel. Installer Python 3.13 eller nyere fra python.org, og åpne denne appen på nytt.',
    begin: 'Start',
    stopped: 'Installasjonen ble stoppet. Start på nytt for å fortsette der den stoppet.',
  },
  steps: {
    label: 'Installasjonstrinn',
    detect: 'Finn Huben',
    wifi: 'Wi-Fi',
    root: 'Åpne Huben',
    backup: 'Sikkerhetskopier den opprinnelige fastvaren',
    deploy: 'Installer Harmony-NG',
    kernel6: 'Linux 6.18 (valgfritt)',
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
    progress: 'Fremdrift for {step}',
    writing: 'Harmony-NG skrives til Huben: la den være tilkoblet.',
  },
  prompt: {
    submit: 'Fortsett',
    yes: 'Ja',
    no: 'Nei',
    choose: 'Velg et alternativ.',
    send_failed: 'Svaret kunne ikke sendes: {error}',
  },
  stop: {
    title: 'Stoppe installasjonen?',
    message:
      'Harmony-NG skrives til Huben. Stopper du nå, kan den bli halvveis installert: start på nytt for å fullføre. Sikkerhetskopien av den opprinnelige fastvaren beholdes.',
    confirm: 'Stopp',
    keep: 'Fortsett å installere',
  },
  done: {
    title: 'Harmony-NG er installert',
    address: 'Adressen til Huben',
    open_web_ui: 'Åpne nettgrensesnittet',
    backup: 'Sikkerhetskopi av den opprinnelige fastvaren',
    backup_hint: 'Ta vare på den: med den settes den opprinnelige fastvaren tilbake på Huben.',
  },
  failed: {
    title: 'Installasjonen stoppet',
    step: 'Ved trinnet {step}',
    retry_hint: 'Prøv igjen fortsetter der installasjonen stoppet.',
    export_log: 'Eksporter loggen',
    log_file: 'harmony-ng-installasjon.log',
    log_saved: 'Loggen ble lagret i {path}',
    log_failed: 'Loggen kunne ikke lagres: {error}',
    invalid_line: 'Installasjonsprogrammet sendte en linje denne appen ikke kan lese.',
    unsupported_version:
      'Dette installasjonsprogrammet er nyere enn denne appen. Bruk appen fra samme Harmony-NG-utgivelse.',
    no_result: 'Installasjonsprogrammet stoppet uten å si hvordan installasjonen endte.',
    io: 'Meldingene fra installasjonsprogrammet kunne ikke leses.',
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
};

export default nb;

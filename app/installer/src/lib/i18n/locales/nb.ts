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
      'Én gang per fjernkontroll, etter at den er åpnet: omtrent 20 minutter med sikkerhetskopien. Harmony-NG-grensesnittet kjører på det.',
    deploy: 'Installer Harmony-NG',
    deploy_hint: 'Installerer grensesnittet på fjernkontrollen. Kjør igjen for å oppdatere.',
    run: 'Kjør',
    run_step: 'Kjør: {step}',
    next_remote:
      'En fjernkontroll til: koble fra denne, koble til den neste og kjør trinnene igjen.',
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
};

export default nb;

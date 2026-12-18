import type { InstallerCatalog } from './en';

const nl: InstallerCatalog = {
  start: {
    title: 'Harmony-NG op een Hub installeren',
    intro:
      'Harmony-NG vervangt de software van een Logitech Harmony Hub. De originele firmware wordt bewaard en gecontroleerd voordat Harmony-NG wordt geïnstalleerd.',
    needs: 'Wat u nodig hebt',
    need_link: 'Een USB-datakabel, of de Hub op hetzelfde netwerk als deze computer',
    need_wifi: 'De naam en het wachtwoord van het wifi-netwerk waarmee de Hub verbinding maakt',
    need_power: 'De Hub aangesloten tijdens de hele installatie',
    python: 'Python {version} op deze computer',
    script: 'Installatieprogramma: {path}',
    script_missing:
      'install_hub.py is niet naast deze app gevonden. Kies het in de map tools van de Harmony-NG-release.',
    choose_script: 'install_hub.py kiezen',
    picked:
      'Dit bestand draait als programma op deze computer: kies het alleen uit een Harmony-NG-release.',
    python_missing:
      'Python 3.13 of nieuwer is nodig en is niet gevonden. Installeer het via python.org en open deze app opnieuw.',
    python_too_old:
      'Python {version} is te oud. Installeer Python 3.13 of nieuwer via python.org en open deze app opnieuw.',
    begin: 'Starten',
    fresh: 'Tweedehands Hub: beginnen zonder apparaten of activiteiten',
    fresh_hint:
      'Laat de Logitech-instellingen van de vorige eigenaar buiten Harmony-NG. Kies dit vóór de eerste installatie: in deze app kan het niet ongedaan worden gemaakt.',
    stopped: 'De installatie is gestopt.',
  },
  steps: {
    label: 'Installatiestappen',
    detect: 'De Hub zoeken',
    wifi: 'Wifi',
    root: 'De Hub openen',
    backup: 'Originele firmware bewaren',
    deploy: 'Harmony-NG installeren',
    kernel6: 'Linux 6.18-systeem',
    verify: 'De Hub controleren',
  },
  status: {
    waiting: 'Wacht',
    running: 'Bezig',
    percent: '{percent}%',
    done: 'Klaar',
    skipped: 'Overgeslagen',
    failed: 'Mislukt',
  },
  run: {
    title: 'Harmony-NG wordt geïnstalleerd',
    writing: 'Er wordt naar de Hub geschreven: laat hem aangesloten.',
    stopping:
      'Bezig met stoppen. De lopende stap krijgt tot een minuut om op te ruimen; het schrijven van het Linux 6.18-systeem wordt nooit afgebroken.',
    stopping_quit:
      'Bezig met stoppen, daarna sluit de app. De lopende stap krijgt tot een minuut om op te ruimen; het schrijven van het Linux 6.18-systeem wordt nooit afgebroken.',
    stopping_kill:
      'Bezig met stoppen. Op Windows wordt de lopende stap meteen beëindigd, zonder op te ruimen; het schrijven van het Linux 6.18-systeem wordt nooit afgebroken.',
    stopping_quit_kill:
      'Bezig met stoppen, daarna sluit de app. Op Windows wordt de lopende stap meteen beëindigd, zonder op te ruimen; het schrijven van het Linux 6.18-systeem wordt nooit afgebroken.',
  },
  prompt: {
    submit: 'Doorgaan',
    yes: 'Ja',
    no: 'Nee',
    choose: 'Kies een optie.',
  },
  stop: {
    title: 'De installatie stoppen?',
    message:
      'Er wordt naar de Hub geschreven. Nu stoppen kan hem half geïnstalleerd achterlaten: start opnieuw om af te ronden. De back-up van de originele firmware blijft bewaard.',
    message_kill:
      'Er wordt naar de Hub geschreven. Op Windows beëindigt stoppen de lopende stap meteen, zonder op te ruimen: de Hub kan half geïnstalleerd blijven, zonder dat Harmony-NG draait, tot u opnieuw begint. Het schrijven van het Linux 6.18-systeem wordt nooit afgebroken. De back-up van de originele firmware blijft bewaard.',
    confirm: 'Stoppen',
    keep: 'Verder installeren',
  },
  done: {
    title: 'Harmony-NG is geïnstalleerd',
    address: 'Adres van de Hub',
    open_web_ui: 'De webinterface openen',
    backup: 'Back-up van de originele firmware',
    backup_hint: 'Bewaar hem: daarmee zet u de originele firmware terug op de Hub.',
    remote_hint:
      'Harmony-NG werkt ook op de Harmony-afstandsbedieningen met scherm: installeer er nu een, of later vanaf het startscherm.',
  },
  remote: {
    open: 'Afstandsbediening installeren',
    title: 'Harmony-NG op een afstandsbediening installeren',
    intro:
      'Voor de Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home en Touch. Elke stap opent in een terminalvenster, waar hij zijn vragen stelt en zijn voortgang toont.',
    before: 'Voordat je begint',
    unplug_hub: 'Koppel de USB-kabel van de Hub los van deze computer',
    plug_remote:
      'Sluit de afstandsbediening aan met een USB-datakabel, op de onderste poort (niet het laadstation)',
    steps: 'Stappen',
    root: 'Afstandsbediening openen',
    root_hint:
      'Eén keer per afstandsbediening: geeft deze computer toegang en bewaart de originele bestanden.',
    kernel6: 'Linux 6.18-systeem',
    kernel6_hint:
      'Eén keer per afstandsbediening, na het openen: ongeveer 20 minuten met de back-up. De Harmony-NG-interface draait erop.',
    deploy: 'Harmony-NG installeren',
    deploy_hint:
      'Installeert de interface van de afstandsbediening. Voer opnieuw uit om bij te werken.',
    run: 'Uitvoeren',
    run_step: 'Uitvoeren: {step}',
    next_remote:
      'Nog een afstandsbediening: koppel deze los, sluit de volgende aan en voer de stappen opnieuw uit.',
    opened: '{step} draait in een terminalvenster: beantwoord daar de vragen.',
    manual: 'Er kon geen terminalvenster worden geopend. Voer deze opdrachten uit in een terminal:',
    manual_detail: 'De terminal meldde: {detail}',
    command: 'Uit te voeren opdrachten',
    close_terminal: 'De stap is klaar. Druk op Enter om dit venster te sluiten.',
    guide: 'Handleiding afstandsbedieningen',
  },
  failed: {
    title: 'De installatie is gestopt',
    step: 'Bij de stap {step}',
    retry_hint: 'Opnieuw proberen voert de installatie opnieuw uit.',
    invalid_line: 'Het installatieprogramma stuurde een regel die deze app niet kan lezen.',
    unsupported_version:
      'Dit installatieprogramma is nieuwer dan deze app. Gebruik de app uit dezelfde Harmony-NG-release.',
    no_result: 'Het installatieprogramma stopte zonder te melden hoe de installatie afliep.',
  },
  hub: {
    address: 'Hub-adres voor de volgende run: {address}',
    resume: 'Als de Hub op dit adres antwoordt, worden de stappen die hij al heeft overgeslagen.',
    forget: 'Dit adres vergeten',
  },
  log: {
    title: 'Foutopsporingslogboek',
    filter: 'Tonen',
    filter_debug: 'Debug',
    filter_info: 'Info',
    filter_warn: 'Waarschuwingen',
    filter_error: 'Fouten',
    level_debug: 'Debug',
    level_info: 'Info',
    level_warn: 'Waarschuwing',
    level_error: 'Fout',
    copy: 'Kopiëren',
    copied: 'Regels gekopieerd',
    copy_failed: 'De regels konden niet worden gekopieerd.',
    export: 'Logboek exporteren',
    file: 'harmony-ng-installatie.log',
    saved: 'Logboek opgeslagen in {path}',
    save_failed: 'Het logboek kon niet worden opgeslagen: {error}',
    empty: 'Nog geen regels.',
    shown: 'Getoonde items: {shown} van {total}',
  },
  errors: {
    python_missing: 'Python 3.13 of nieuwer is niet gevonden.',
    python_too_old:
      'Python {version} is te oud: het installatieprogramma heeft 3.13 of nieuwer nodig.',
    script_missing: '{path} is niet gevonden.',
    busy: 'Er loopt al een installatie.',
    spawn: 'Het installatieprogramma kon niet starten: {detail}',
    unknown: 'Er ging iets mis: {detail}',
  },
};

export default nl;

import type { InstallerCatalog } from './en';

const nl: InstallerCatalog = {
  start: {
    repair: 'Een Hub die niet meer start',
    repair_hint:
      'Een Hub met USB-herstel (U-Boot-NG): schrijf zijn systeem opnieuw, via USB of, bij een Hub Pro 2400, via het netwerk.',
    title: 'Wat wilt u installeren?',
    intro:
      'Harmony-NG vervangt de software van de Logitech Harmony Hub en van zijn afstandsbedieningen met scherm. De originele bestanden worden bewaard en gecontroleerd voordat Harmony-NG wordt geïnstalleerd.',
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
    uboot_ng: 'Installeer ook USB-herstel (U-Boot-NG)',
    uboot_ng_hint:
      'Voegt een bootloader toe waarmee een Hub die niet meer start via USB hersteld kan worden, zonder seriële kabel. Alleen Harmony Hub, niet de Pro 2400. Optioneel: de Hub werkt zonder net zo. Daarmee start Pair ingedrukt bij het aanzetten het USB-herstel in plaats van de fabrieksreset.',
    stopped: 'De installatie is gestopt.',
    network: 'Hubs op uw netwerk',
    searching: 'Hubs op uw netwerk zoeken…',
    none_found: 'Geen Hub heeft geantwoord op uw netwerk.',
    search_again: 'Opnieuw zoeken',
    address: 'Hub niet in de lijst? Het IP-adres',
    address_hint: 'Voor een Hub op een ander netwerk of VLAN, dat de zoekopdracht niet bereikt.',
    address_use: 'Dit adres gebruiken',
    address_invalid: 'Voer een IP-adres in zoals 192.168.1.20, of een hostnaam.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Originele firmware · {address}',
    hub_stock_version: 'Originele firmware {version} · {address}',
    update: 'Bijwerken via het netwerk',
    update_hub: '{name} bijwerken via het netwerk',
    install: 'Installeren',
    install_hub: 'Harmony-NG installeren op {name}',
    usb: 'Een Hub via USB',
    remote: 'Een afstandsbediening',
    remote_hint:
      'Een Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home of Touch, ook voor een eerder geïnstalleerde Hub',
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
  steps_remote: {
    detect: 'De afstandsbediening zoeken',
    root: 'Afstandsbediening openen',
    backup: 'Originele bestanden back-uppen',
    kernel6: 'Linux 6.18-systeem',
    deploy: 'De interface van de afstandsbediening installeren',
    verify: 'De afstandsbediening controleren',
    network: 'USB-netwerk',
  },
  status: {
    waiting: 'Wacht',
    running: 'Bezig',
    percent: '{percent}%',
    done: 'Klaar',
    skipped: 'Overgeslagen',
    failed: 'Mislukt',
  },
  progress: {
    amount: '{done} van {total}',
    stalled: 'al {time} geen gegevens',
    left: 'nog ongeveer {time}',
    left_soon: 'nog minder dan een minuut',
    waited: '{elapsed} van hoogstens {limit}',
  },
  run: {
    title_recovery: 'De Hub wordt hersteld',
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
    writing_remote: 'Er wordt naar de afstandsbediening geschreven: laat hem aan de USB-kabel.',
    uncut:
      'Het Linux 6.18-systeem wordt geschreven: houd de Hub aangesloten. Dit deel wordt nooit afgebroken.',
    uncut_remote:
      'Het Linux 6.18-systeem wordt geschreven: houd de afstandsbediening aan de USB-kabel. Dit deel wordt nooit afgebroken.',
    stopping_uncut:
      'Stopt zodra het Linux 6.18-systeem is geschreven: houd het apparaat tot dan aangesloten.',
    slow_link:
      'De USB-verbinding is traag ({rate} KB/s): een back-up kan een uur duren. Steek de kabel in een poort van de computer zelf, niet in een hub, dock of monitor, of probeer een andere datakabel.',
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
    message_remote:
      'Er wordt naar de afstandsbediening geschreven. Nu stoppen kan hem half geïnstalleerd achterlaten: begin opnieuw om af te ronden. De back-up van de originele bestanden blijft bewaard.',
    message_kill_remote:
      'Er wordt naar de afstandsbediening geschreven. Op Windows beëindigt stoppen de lopende stap meteen, zonder opruimen: de afstandsbediening kan half geïnstalleerd blijven tot u opnieuw begint. Het schrijven van het Linux 6.18-systeem wordt nooit afgebroken. De back-up van de originele bestanden blijft bewaard.',
    message_uncut:
      'Het Linux 6.18-systeem wordt geschreven. Afgebroken kan de Hub daarna niet meer starten, dus de installatie stopt pas aan het eind van dit deel, binnen enkele minuten. Houd de Hub tot dan aangesloten.',
    message_uncut_remote:
      'Het Linux 6.18-systeem wordt geschreven. Afgebroken kan de afstandsbediening daarna niet meer starten, dus de installatie stopt pas aan het eind van dit deel, binnen enkele minuten. Houd de afstandsbediening tot dan aan de USB-kabel.',
    confirm_uncut: 'Stoppen na dit deel',
  },
  done: {
    recovery_title: 'De Hub is hersteld',
    recovery_hint:
      'De Hub draait het Linux 6.18-systeem van deze release, met zijn instellingen. Bij een Hub waarvan de installatie of terugzetting werd afgebroken, moet dat hulpmiddel opnieuw lopen. De webinterface kan een minuut nodig hebben om te antwoorden.',
    recovery_remote_title: 'De afstandsbediening is hersteld',
    recovery_remote_hint: 'De afstandsbediening draait weer Harmony-NG, met zijn instellingen.',
    title: 'Harmony-NG is geïnstalleerd',
    address: 'Adres van de Hub',
    open_web_ui: 'De webinterface openen',
    backup: 'Back-up van de originele firmware',
    backup_hint: 'Bewaar hem: daarmee zet u de originele firmware terug op de Hub.',
    remote_hint:
      'Harmony-NG werkt ook op de Harmony-afstandsbedieningen met scherm: installeer er nu een, of later vanaf het startscherm.',
    remote_title: 'Afstandsbediening klaar',
    remote_backup: 'Back-up van de originele bestanden van de afstandsbediening',
    remote_backup_hint:
      'Bewaar hem: daarmee zet u de originele bestanden terug op de afstandsbediening.',
    another: 'Nog een afstandsbediening',
    another_hint:
      'Nog een afstandsbediening: koppel deze los, sluit de volgende aan en installeer hem.',
    remote_ui: 'Interface van de afstandsbediening (remote_ui)',
    paired: 'Gekoppeld aan de Hub',
    unpaired: 'Nog niet gekoppeld aan een Hub',
    unpaired_hint:
      'Open op de afstandsbediening Settings > System > RF Pairing & Link > Start Pairing to Hub en klik daarna binnen 30 seconden op Koppelen in de web-app van de Hub (Instellingen > Afstandsbedieningen).',
    finish: 'Voltooien',
    no_rollback:
      'De back-up is overgeslagen: zonder back-up kan deze Hub niet terug naar de firmware van Logitech.',
    no_rollback_remote:
      'Een back-up is overgeslagen: zonder die back-up kan deze afstandsbediening niet terug naar de originele firmware.',
  },
  remote: {
    open: 'Afstandsbediening installeren',
    title: 'Sluit de afstandsbediening aan',
    intro:
      'Voor de Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home en Touch. Zodra hij is aangesloten, voert de installatie haar stappen na elkaar uit in dit venster.',
    before: 'Voordat je begint',
    unplug_hub: 'Koppel de USB-kabel van de Hub los van deze computer',
    plug_remote:
      'Sluit de afstandsbediening aan met een USB-datakabel, op de onderste poort (niet het laadstation)',
    steps: 'Stappen',
    root_hint:
      'Een afstandsbediening met de originele firmware, eenmalig: geeft deze computer toegang en bewaart de originele bestanden.',
    kernel6_hint:
      'Het systeem waarop de Harmony-NG-interface draait: de eerste keer 10 tot 40 minuten, met de back-up; bijgewerkt bij elke nieuwe versie.',
    deploy_hint: 'De interface van de afstandsbediening, bijgewerkt bij elke nieuwe versie.',
    next_remote:
      'Nog een afstandsbediening: koppel deze los, sluit de volgende aan en begin opnieuw. Installeer bij elke nieuwe Harmony-NG-versie elke afstandsbediening opnieuw: stappen die al gedaan zijn, worden overgeslagen.',
    no_answer:
      'Een afstandsbediening die met een oudere versie is ingesteld, reageert na opnieuw aansluiten misschien niet: start hem opnieuw op met de USB-kabel aangesloten en begin dan opnieuw.',
    guide: 'Handleiding afstandsbedieningen',
    start: 'Op deze afstandsbediening installeren',
    stopped: 'De installatie van de afstandsbediening is gestopt.',
    plug_direct:
      'In een poort van de computer zelf: een hub, dock of monitor kan de back-up erg traag maken',
  },
  recovery: {
    open: 'Herstellen',
    title: 'Een Hub in USB-herstel herstellen',
    intro:
      'Voor een Hub met USB-herstel (U-Boot-NG) die niet meer start. Het Linux 6.18-systeem van deze release wordt opnieuw geschreven; de instellingen, apparaten en activiteiten blijven.',
    before: 'Voordat u begint',
    enter:
      'Koppel de Hub los. Houd Pair ingedrukt terwijl u hem met een USB-datakabel op deze computer aansluit, tot het lampje oranje wordt.',
    auto: 'Een Hub die steeds vanzelf herstart, gaat na zeven pogingen vanzelf in USB-herstel: het lampje is oranje. Een Hub die vastloopt of werd losgekoppeld niet: gebruik Pair.',
    pro: 'Een Hub Pro 2400 wordt via het netwerk hersteld: verbind hem via Ethernet met dit netwerk.',
    remote:
      'Een afstandsbediening met scherm en USB-herstel wordt via USB hersteld: sluit hem aan op deze computer en houd OK en Dempen ingedrukt terwijl hij start, tot het scherm de fastboot-balk toont. Een afstandsbediening waarvan het systeem niet start, toont die vanzelf.',
    steps: 'Stappen',
    kernel6_hint: 'De kernel en het root-bestandssysteem van deze release.',
    verify_hint: 'De Hub start zijn systeem opnieuw.',
    start: 'Deze Hub herstellen',
    stopped: 'Het herstel is gestopt.',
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
  backup: {
    skip: 'Back-up overslaan',
    skip_hint_hub:
      'Alleen voor een Hub waarvan je de originele firmware al hebt bewaard. Het installatieprogramma vraagt het voordat het zonder back-up verdergaat.',
    skip_hint_remote:
      'Staat er al een volledige back-up van het systeem van deze afstandsbediening op deze computer, dan wordt die bewaard. Zo niet, dan vraagt het installatieprogramma het voordat het verdergaat.',
  },
  diagnose: {
    help: 'Werkt er iets niet?',
    hint: 'Controleer de verbinding met de Hub en de afstandsbediening, zonder iets te installeren',
    open: 'Diagnose',
    title: 'Diagnose',
    intro:
      'Controleert deze computer, en de Hub en de afstandsbediening die hij bereikt. Daarop wordt niets geïnstalleerd of gewijzigd.',
    computer: 'Deze computer',
    hub: 'Hub',
    remote: 'Afstandsbediening',
    status_ok: 'OK',
    status_warn: 'Let op',
    status_fail: 'Probleem',
    running: 'Bezig met controleren… Bij een trage verbinding kan dit een minuut duren.',
    again: 'Opnieuw controleren',
    export: 'Rapport exporteren',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Rapport opgeslagen in {path}',
    report_hint:
      'Het rapport bevat deze resultaten en het foutopsporingslogboek, ook dat van de laatste installatie. Er staat geen wachtwoord in, maar wel de namen en netwerkadressen van je Hubs: lees het voordat je het aan een openbare melding toevoegt.',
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
  script: {
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'De OpenSSH-client is niet gevonden ({missing})',
      ssh_key: 'SSH-sleutel {name}',
      no_ssh_key:
        'Geen SSH-sleutel van Harmony-NG op deze computer: de eerste installatie maakt er een',
      hub_no_usb: 'Geen Hub via USB',
      hub_usb: 'Hub via USB',
      hub_usb_ng: 'Hub via USB, met Harmony-NG',
      hubs: 'Op het netwerk: {names}',
      no_hubs: 'Geen Hub heeft op het netwerk geantwoord',
      remote_no_usb: 'Geen afstandsbediening via USB',
      remote_hid: 'Afstandsbediening via USB, originele firmware {version}',
      remote_driver:
        'Afstandsbediening via USB, maar deze computer heeft geen stuurprogramma voor het USB-netwerk',
      remote_usb: 'Afstandsbediening via USB, op het USB-netwerk',
      remote_address:
        'De USB-netwerkadapter heeft alleen het adres {ip}, waarmee de afstandsbediening niet bereikbaar is',
      address: 'USB-netwerkadapter op {ip}',
      ssh_silent:
        '{ip} antwoordt niet via SSH (originele firmware nog niet geopend, of bezig met herstarten)',
      ssh_key_changed:
        'De SSH-hostsleutel van {ip} is gewijzigd sinds deze computer hem voor het laatst zag',
      ssh_timeout:
        'De SSH-login op {ip} kreeg niet op tijd antwoord: het apparaat is misschien bezig of start opnieuw. Controleer over een minuut opnieuw',
      ssh_refused: 'root kan niet via SSH inloggen op {ip} met de sleutel van deze computer',
      ssh: 'root logt via SSH in op {ip}',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} MB vrij in {folder}',
      no_api: 'De services van Harmony-NG antwoorden niet op de Hub',
      channel_update: 'Updatekanaal {channel}: {version} is beschikbaar',
      channel: 'Updatekanaal {channel}: bijgewerkt',
      plugins_stale: 'Plug-ins voor een ander platform, die niet starten: {names}',
      plugins: 'Plug-ins die bij dit systeem passen: {count}',
      no_speed: 'De snelheidstest kreeg geen antwoord',
      speed_slow:
        'Trage USB-verbinding: {up} KB/s heen, {down} KB/s terug. Steek de kabel in een poort van de computer zelf (niet in een hub, dock of monitor), of probeer een andere datakabel',
      speed: 'Verbinding: {up} KB/s heen, {down} KB/s terug',
    },
    detect: {
      recovery_searching: 'Een Hub in USB-herstel zoeken, via USB en op het netwerk',
      recovery_usb: 'Een Hub in USB-herstel gevonden via USB ({version})',
      recovery_udp: 'Een Hub Pro 2400 in herstel gevonden op {address} ({version})',
      recovery_remote: 'Afstandsbediening in USB-herstel gevonden via USB ({version})',
      looking: 'Zoeken naar de Hub',
      ssh_system: 'De Hub op {ip} antwoordt via SSH (Linux 6.18-systeem)',
      ssh_ng3: 'De Hub op {ip} antwoordt via SSH (originele kernel, Harmony-NG 3.x)',
      ssh_rooted: 'De Hub op {ip} antwoordt via SSH (originele firmware, al geopend)',
      lan: 'Hub op het netwerk op {ip} (nog niet geopend)',
      usb: 'Hub via USB',
      usb_ng: 'Hub via USB met Harmony-NG; root logt nog niet in via SSH op {ip}',
      searching: 'Hubs op het netwerk zoeken',
      remote_looking: 'Afstandsbediening op USB zoeken',
      remote_ssh_stock: 'De afstandsbediening antwoordt via SSH (originele kernel, al geopend)',
      remote_ssh_system: 'De afstandsbediening antwoordt via SSH (Linux 6.18-systeem)',
      remote_hid: '{model} op USB, originele firmware {version}',
      remote_http:
        'Afstandsbediening op haar USB-netwerk met de originele firmware (nog niet geopend)',
      remote_network: 'Afstandsbediening op USB; haar USB-netwerk antwoordt nog niet',
    },
    network: {
      remote_after_root: 'Het USB-netwerk van de afstandsbediening komt zodra hij geopend is',
      remote_up: 'De afstandsbediening antwoordt op {ip}',
      remote_waiting: 'Wachten op het USB-netwerk van de afstandsbediening',
      remote_driver: 'Windows heeft het USB-netwerkstuurprogramma van de afstandsbediening nodig',
      remote_address:
        'De USB-netwerkadapter van de afstandsbediening krijgt een adres (Windows vraagt om beheerdersrechten)',
    },
    wifi: {
      rooted: 'De Hub is al geopend',
      on_network: 'De Hub is al op het netwerk',
      harmony_ng: 'Harmony-NG draait al op de Hub',
      settings: 'Wifi-instellingen',
      kept: 'De Hub houdt zijn wifi (de volgende stap controleert of hij verbonden is)',
      set: 'De volgende stap stuurt de instellingen voor ‘{ssid}’ via USB',
    },
    root: {
      ssh_works: 'Root-toegang via SSH werkt al',
      rooting: 'De Hub wordt geopend (SSH-toegang, back-up van de originele firmware)',
      usb_key: 'Uw SSH-sleutel wordt via USB geïnstalleerd',
      done: 'Root-toegang via SSH werkt op {ip}',
      remote_rooting: 'Afstandsbediening openen (SSH-toegang, back-up van de originele bestanden)',
    },
    backup: {
      ng3: 'De Hub draait niet meer de originele firmware: Harmony-NG is geïnstalleerd',
      system: 'De Hub draait niet meer de originele firmware: hij draait het Linux 6.18-systeem',
      earlier: 'Eerder gemaakt: {path}',
      saving: 'Back-up van /cache en /data',
      saved: 'Opgeslagen en gecontroleerd: {path}',
      remote_system: 'De afstandsbediening draait al het Linux 6.18-systeem',
      remote_saving: 'Back-up van /data, /opt/luadraws en /etc van de afstandsbediening',
      skipped_none: 'Overgeslagen: er staat geen back-up op deze computer om naar terug te gaan',
    },
    kernel6: {
      recovery_writing: 'Het Linux 6.18-systeem van deze release wordt geschreven',
      recovery_kernel: 'De kernel wordt geschreven',
      recovery_root: 'Het root-bestandssysteem wordt geschreven',
      recovery_linux: 'De kernel van de afstandsbediening schrijven',
      recovery_remote_done: 'De kernel van de afstandsbediening is geschreven',
      recovery_done: 'De kernel en het root-bestandssysteem zijn geschreven',
      kept: 'De Hub houdt zijn Linux 6.18-systeem',
      moved: 'De Hub draait het Linux 6.18-systeem (verplaatst van {old} naar {new})',
      switching: 'Overstappen naar het Linux 6.18-systeem',
      updating: 'Het Linux 6.18-systeem wordt bijgewerkt',
      unchanged: 'De Hub heeft deze kernel en dit root-bestandssysteem al',
      done: 'De Hub draait het Linux 6.18-systeem',
      uboot_ng: 'De Hub draait het Linux 6.18-systeem, met USB-herstel (U-Boot-NG)',
      uboot_ng_refused:
        'De Hub draait het Linux 6.18-systeem; USB-herstel (U-Boot-NG) is niet geïnstalleerd, er is niets geschreven',
      remote_kept: 'De afstandsbediening houdt haar Linux 6.18-systeem',
      remote_preparing: 'Installeren wat de overstap nodig heeft op de originele kernel',
      remote_done: 'De afstandsbediening draait het Linux 6.18-systeem',
      remote_unchanged: 'De afstandsbediening heeft deze kernel en dit root-bestandssysteem al',
    },
    deploy: {
      deploying: 'Harmony-NG wordt geïnstalleerd',
      done: 'Harmony-NG geïnstalleerd',
    },
    verify: {
      recovery_starting: 'De Hub wordt gestart',
      recovery_done: 'De Hub heeft zijn systeem gestart',
      recovery_remote_starting: 'De afstandsbediening starten',
      recovery_remote_done: 'De afstandsbediening heeft zijn systeem gestart',
      checking: 'De diensten en de webinterface worden gecontroleerd',
      moved: 'De Hub is na de installatie verplaatst van {old} naar {new}',
      done: 'De diensten draaien en de webinterface antwoordt',
      plugins: 'Plug-ins worden bijgewerkt voor dit systeem: {count}',
      done_plugins:
        'De diensten draaien en de webinterface antwoordt. Werk deze plug-ins bij in Instellingen, Plug-ins: {names}',
      done_plugins_unchecked:
        'De diensten draaien en de webinterface antwoordt. De plug-ins konden niet worden gecontroleerd: kijk in Instellingen, Plug-ins.',
      remote_checking: 'Controleren of de interface van de afstandsbediening draait',
      remote_paired:
        'De interface van de afstandsbediening {version} draait; de afstandsbediening is gekoppeld aan een Hub',
      remote_unpaired:
        'De interface van de afstandsbediening {version} draait; de afstandsbediening is nog niet gekoppeld aan een Hub',
    },
    prompt: {
      host_key:
        'De SSH-hostsleutel van {ip} is veranderd (Hub opnieuw geopend, gereset of vervangen?). De oude sleutel vergeten en de nieuwe vertrouwen?',
      hub_ip: 'Het IP-adres van de Hub op je netwerk',
      method: 'Hoe is de Hub verbonden?',
      method_usb: 'USB-kabel (Harmony Hub)',
      method_lan: 'Alleen netwerk (Harmony Pro 2400, of een Hub die USB niet ziet)',
      wifi_setup: 'De wifi van de Hub nu instellen? (Nee: hij zit al op je 2,4 GHz-netwerk)',
      wifi_ssid: 'Naam van het wifi-netwerk (2,4 GHz)',
      wifi_ssid_empty: 'De netwerknaam mag niet leeg zijn. Naam van het wifi-netwerk (2,4 GHz)',
      wifi_password: 'Wifi-wachtwoord voor ‘{ssid}’',
      root_wifi_ssid: 'Naam van het wifi-netwerk (2,4 GHz)',
      root_wifi_password: 'Wifi-wachtwoord voor ‘{ssid}’',
      battery:
        'Krijgt de Hub stroom van een bron met accu (powerbank, laptop)? Een stroomonderbreking terwijl de kernel wordt geschreven kan hem onbruikbaar maken.',
      battery_stock:
        'Krijgt de Hub stroom van een bron met accu (powerbank, laptop)? Een stroomonderbreking terwijl de kernel wordt geschreven kan hem onbruikbaar maken. Alles in /cache wordt gewist (het Linux 6.18-systeem maakt een nieuwe; de installatie zet daarna de bestanden van Harmony-NG terug).',
      battery_old_layout:
        'Krijgt de Hub stroom van een bron met accu (powerbank, laptop)? Een stroomonderbreking terwijl de kernel wordt geschreven kan hem onbruikbaar maken. Alles in /cache behalve de opstartvlaggen wordt gewist (de installatie zet daarna de bestanden van Harmony-NG terug).',
      firmware_update:
        'De firmware is niet de nieuwste. Eerst de nieuwste officiële firmware ({version}) downloaden en installeren?',
      icons:
        '{file} is niet gevonden. Nu maken (ongeveer 1.350 apparaat- en activiteitpictogrammen, uit een back-up van een afstandsbediening op deze computer als die er is, anders uit de afstandsbedieningsfirmware van Logitech)?',
      fallback_wifi_ssid:
        'Naam van het reserve-wifinetwerk (leeg laten om over te slaan, alleen Ethernet)',
      fallback_wifi_password: 'Wachtwoord van het reserve-wifinetwerk (leeg voor een open netwerk)',
      method_update: '{name} op {address} bijwerken via het netwerk (Harmony-NG)',
      method_install: 'Installeren op {name} op {address} (originele firmware)',
      remote_driver:
        'Het USB-netwerkstuurprogramma voor de afstandsbediening nu installeren? Windows vraagt om beheerdersrechten.',
      remote_switch:
        'De afstandsbediening start opnieuw op met het Linux 6.18-systeem. Houd hem opgeladen en aan de USB-kabel tot hij terug is (10 tot 40 minuten met de back-up). Doorgaan?',
    },
    error: {
      recovery_not_found: 'Binnen {limit} s is geen Hub in USB-herstel gevonden.',
      recovery_several: 'Er zijn {count} Hubs in USB-herstel gevonden.',
      recovery_images: 'Het Linux 6.18-systeem van deze release is niet bruikbaar: {detail}',
      recovery_usb_access: 'De Hub in USB-herstel kan niet worden geopend: {detail}',
      recovery_not_hub:
        'Het apparaat in fastbootmodus is geen Hub in USB-herstel ({version}): er is niets geschreven.',
      recovery_device: 'De Hub in USB-herstel antwoordt niet meer: {detail}',
      recovery_write: 'Het schrijven van {part} is mislukt: {detail}',
      recovery_no_start: 'De Hub heeft zijn systeem niet binnen {limit} s gestart.',
      recovery_remote_no_start:
        'De afstandsbediening heeft zijn systeem niet binnen {limit} s gestart.',
      host_key_changed: 'De SSH-hostsleutel van {ip} is veranderd.',
      unknown_kernel: '{ip} draait kernel {release}: geen Harmony Hub.',
      no_address: 'Er is geen adres van de Hub opgegeven.',
      root_failed:
        'Het openen van de Hub is gestopt (afsluitcode {status}); zie het foutopsporingslogboek.',
      no_ssh: 'De Hub is geopend, maar root logt niet in via SSH op {ip}.',
      no_ssh_usb_key:
        'De SSH-sleutel is via USB geïnstalleerd, maar root logt niet in via SSH op {ip}.',
      usb_network:
        'De Hub via USB draait Harmony-NG, maar SSH antwoordt niet op zijn USB-netwerk ({ip}) en niet via wifi.',
      ssh_key: 'Geen SSH-sleutel om via USB te installeren: {error}',
      usb_key_failed:
        'De Hub heeft via USB geen SSH-sleutel aangenomen (afsluitcode {status}); zie het foutopsporingslogboek.',
      backup_failed:
        'Geen gecontroleerde back-up van de originele firmware: er wordt niets meer naar de Hub geschreven.',
      kernel6_required:
        'Deze Harmony-NG heeft het Linux 6.18-systeem nodig; de Hub draait de originele kernel.',
      kernel6_failed:
        'Het schrijven van het Linux 6.18-systeem is gestopt (afsluitcode {status}); zie het foutopsporingslogboek.',
      deploy_missing: 'deploy_hub.py is niet gevonden naast het installatieprogramma.',
      deploy_failed:
        'De installatie van Harmony-NG is gestopt (afsluitcode {status}); zie het foutopsporingslogboek.',
      verify_ssh: 'SSH naar {ip} is mislukt: de diensten konden niet worden gecontroleerd.',
      verify_daemon: 'hub_daemon draait niet op de Hub.',
      verify_web: 'De webinterface antwoordt niet op {ip}:{port}.',
      internal: 'Onverwachte fout: {error}',
      no_ssh_client: 'De OpenSSH-client is niet gevonden ({missing}).',
      known_hosts: 'Het known_hosts-bestand van SSH is niet bruikbaar: {problem}',
      cancelled: 'Geannuleerd: er is niets meer gedaan.',
      cancelled_stop: 'Geannuleerd: {stop}.',
      interrupted: 'Onderbroken.',
      interrupted_stop: 'Onderbroken: {stop}.',
      interrupted_step: 'Onderbroken',
      ng_no_ssh:
        '{name} op {ip} draait Harmony-NG, maar root logt niet in via SSH vanaf deze computer.',
      remote_unknown_kernel:
        'Het apparaat op {ip} draait kernel {release}: geen Harmony-afstandsbediening.',
      remote_tool_missing: '{tool} is niet gevonden naast het installatieprogramma.',
      remote_driver:
        'Het USB-netwerk van de afstandsbediening heeft geen stuurprogramma op deze computer.',
      remote_no_ssh:
        'De afstandsbediening antwoordt via SSH, maar root logt niet in met de sleutel van deze computer.',
      remote_address:
        'De USB-netwerkadapter van de afstandsbediening heeft geen adres op het netwerk van de afstandsbediening.',
      remote_ssh_silent: 'De afstandsbediening is er op {ip}, maar SSH antwoordt niet.',
      remote_no_answer:
        'Het USB-netwerk van de afstandsbediening is er, maar de afstandsbediening antwoordt niet op {ip}.',
      remote_usb_access: '{details}',
      remote_none: 'Geen afstandsbediening gevonden op USB.',
      remote_root_failed:
        'Het openen van de afstandsbediening is gestopt (afsluitstatus {status}); zie het foutopsporingslogboek.',
      remote_no_ssh_after_root:
        'De afstandsbediening is geopend, maar root logt niet in via SSH op {ip}.',
      remote_backup_failed:
        'Geen gecontroleerde back-up van de afstandsbediening: er wordt niets meer naar geschreven.',
      remote_kernel6_required:
        'Deze Harmony-NG heeft het Linux 6.18-systeem nodig; de afstandsbediening draait de originele kernel.',
      remote_deploy_failed:
        'Het installeren van Harmony-NG op de afstandsbediening is gestopt (afsluitstatus {status}); zie het foutopsporingslogboek.',
      remote_kernel6_failed:
        'Het schrijven van het Linux 6.18-systeem naar de afstandsbediening is gestopt (afsluitstatus {status}); zie het foutopsporingslogboek.',
      remote_verify_ssh:
        'SSH naar de afstandsbediening mislukt: de interface kon niet worden gecontroleerd.',
      remote_verify_ui: 'De interface van de afstandsbediening (remote_ui) draait niet.',
      remote_verify_version: 'De interface van de afstandsbediening is niet die van deze versie.',
      remote_hub_on_usb: 'Er zit een Harmony Hub op USB, geen afstandsbediening.',
    },
    hint: {
      recovery_not_found:
        'Houd Pair ingedrukt terwijl u de Hub aansluit, tot het lampje oranje wordt, en begin opnieuw. Een Hub Pro 2400 moet via Ethernet op dit netwerk zitten.',
      recovery_several: 'Sluit alleen de Hub aan die u wilt herstellen en begin opnieuw.',
      recovery_images: 'Gebruik de installer van een volledige Harmony-NG-release.',
      recovery_usb_access:
        'Installeer op Linux de udev-regel van de release (tools/udev/60-harmony.rules), sluit de Hub opnieuw aan en begin opnieuw.',
      recovery_not_hub:
        'Koppel andere apparaten in fastbootmodus los, zoals een telefoon, en begin opnieuw.',
      recovery_device:
        'Laat de Hub aangesloten: hij blijft in USB-herstel tot er een systeem is geschreven. Begin opnieuw; is het lampje uit, houd dan Pair ingedrukt terwijl u hem aansluit.',
      recovery_write:
        'Laat de Hub aangesloten en begin opnieuw: hij blijft in USB-herstel tot er een systeem is geschreven.',
      recovery_no_start:
        'Is het lampje oranje, dan staat hij weer in USB-herstel: begin opnieuw en stuur het geëxporteerde logboek als het opnieuw gebeurt.',
      recovery_remote_no_start:
        'Toont hij het logo met de fastboot-balk, dan staat hij weer in USB-herstel: begin opnieuw en stuur het geëxporteerde logboek als het weer gebeurt.',
      host_key_changed:
        'Controleer of {ip} je Hub is, start de installatie dan opnieuw en accepteer de nieuwe sleutel.',
      check_address: 'Controleer het adres van de Hub.',
      enter_address: 'Voer het adres van de Hub in.',
      root_failed:
        'Los de oorzaak op die het foutopsporingslogboek noemt en start de installatie opnieuw.',
      no_ssh: 'Controleer of {ip} het adres van de Hub is en start de installatie opnieuw.',
      usb_network:
        'Trek de USB-kabel los, sluit hem opnieuw aan en wacht een minuut: deze computer moet een netwerkadapter voor de Hub instellen (adres 192.168.7.2). Start daarna de installatie opnieuw.',
      ssh_key: 'Los het probleem met de genoemde sleutel op en start de installatie opnieuw.',
      usb_key_failed:
        'Als het foutopsporingslogboek zegt dat de Hub al een sleutel heeft, of de Hub Harmony-NG 3.x draait (dat via USB geen sleutel aanneemt), kopieer dan de sleutel waarmee de Hub is geopend (de harmony_owner_-bestanden in de map .ssh van de computer die hem opende) naar de map .ssh van deze computer en start de installatie opnieuw.',
      backup_failed:
        'Los de oorzaak op die het foutopsporingslogboek noemt en start de installatie opnieuw.',
      kernel6_required: 'Start de installatie opnieuw met het Linux 6.18-systeem.',
      deploy_missing: 'Gebruik het installatieprogramma van een volledig releasepakket.',
      verify_ssh: 'Wacht tot de Hub terug is en open dan de webinterface in een browser.',
      verify_daemon: 'Bekijk /tmp/harmony-init.log op de Hub.',
      verify_web:
        'Wacht een minuut en open hem in een browser; bekijk /tmp/harmony-init.log op de Hub.',
      kernel_write:
        'Lees de laatste regels van het foutopsporingslogboek: als daar staat dat het schrijven van de kernel is mislukt, herstart de Hub dan niet en start de installatie meteen opnieuw.',
      resume:
        'Start de installatie opnieuw: ze controleert de Hub en slaat de stappen over die al klaar zijn.',
      run_again: 'Start de installatie opnieuw.',
      no_ssh_client:
        'Installeer de OpenSSH-client (Windows: Instellingen > Optionele onderdelen > OpenSSH-client) en start de installatie opnieuw.',
      known_hosts: 'Corrigeer de eigenaar van het genoemde bestand.',
      ng_no_ssh:
        'Start de installatie op de computer die Harmony-NG op deze Hub heeft geïnstalleerd: die heeft de SSH-sleutel van de Hub. Is de Hub net opnieuw gestart, wacht dan een minuut en probeer het opnieuw.',
      remote_kernel_write:
        'Lees de laatste regels van het foutopsporingslogboek: als daar staat dat het schrijven van de kernel mislukt is, start de afstandsbediening dan niet opnieuw op en voer de installatie meteen opnieuw uit.',
      remote_resume:
        'Voer de installatie opnieuw uit: die controleert de afstandsbediening en slaat de stappen over die al gedaan zijn.',
      remote_driver:
        'Installeer het stuurprogramma (Windows vraagt om beheerdersrechten) en voer de installatie daarna opnieuw uit.',
      remote_driver_manual:
        'Windows kon het stuurprogramma voor het USB-netwerk van de afstandsbediening niet zelf installeren. Klik in Apparaatbeheer met de rechtermuisknop op de afstandsbediening (een serieel USB-apparaat of COM-poort, of een apparaat met een waarschuwingsteken) en kies Stuurprogramma bijwerken > Op mijn computer naar stuurprogramma’s zoeken > Kiezen uit een lijst met beschikbare stuurprogramma’s op mijn computer > Netwerkadapters > Microsoft > Remote NDIS Compatible Device, en bevestig. Staat Netwerkadapters niet in de lijst, gebruik dan Diskette en open C:\\Windows\\INF\\netrndis.inf. Voer de installatie daarna opnieuw uit.',
      remote_no_ssh:
        'Voer de installatie uit op de computer die deze afstandsbediening heeft geopend: die heeft de SSH-sleutel.',
      remote_address_windows:
        'Voer de installatie opnieuw uit en sta de wijziging toe wanneer Windows om beheerdersrechten vraagt: alleen deze adapter krijgt een adres.',
      remote_address_command:
        'Geef hem er een in een terminal en voer de installatie daarna opnieuw uit: {command}',
      remote_ssh_silent:
        'Start de afstandsbediening opnieuw op met de USB-kabel aangesloten en voer de installatie daarna opnieuw uit: met de originele kernel start SSH via USB alleen als de afstandsbediening opstart met de kabel aangesloten.',
      remote_no_answer:
        'Start de afstandsbediening opnieuw op met de USB-kabel aangesloten (een afstandsbediening die met een oudere versie is ingesteld, geeft deze computer tot dan misschien geen adres) en voer de installatie daarna opnieuw uit.',
      remote_no_answer_windows:
        'Start de afstandsbediening opnieuw op met de USB-kabel aangesloten (een afstandsbediening die met een oudere versie is ingesteld, geeft deze computer tot dan misschien geen adres) en voer de installatie daarna opnieuw uit. Antwoordt hij nog steeds niet, installeer dan het USB-netwerkstuurprogramma van de afstandsbediening opnieuw (tools/setup_remote_driver.ps1, als beheerder): dat geeft de adapter een adres.',
      remote_usb_access:
        'Geef deze computer toegang tot de afstandsbediening (op Linux de udev-regel uit de handleiding voor de afstandsbediening) en voer de installatie daarna opnieuw uit.',
      remote_plug:
        'Sluit de afstandsbediening aan met een USB-datakabel op de onderste poort (niet het laadstation), zet hem aan en voer de installatie daarna opnieuw uit.',
      remote_restart:
        'Start de afstandsbediening opnieuw op met de USB-kabel aangesloten en voer de installatie daarna opnieuw uit.',
      remote_hub_on_usb:
        'Koppel de USB-kabel van de Hub los, sluit de afstandsbediening aan met een USB-datakabel op de onderste poort en voer de installatie daarna opnieuw uit.',
    },
    stop: {
      killed: '{tool} is midden in zijn stap beëindigd',
      killed_restarted:
        '{tool} is midden in zijn stap beëindigd; de diensten van de Hub zijn opnieuw gestart',
      killed_not_restarted:
        '{tool} is midden in zijn stap beëindigd; de diensten van de Hub konden niet opnieuw starten: voer /data/harmony/init.sh start uit op {ip}',
      ended: '{tool} is midden in zijn stap gestopt en heeft die afgemaakt',
      timeout:
        '{tool} heeft zijn stap niet binnen {seconds} s afgemaakt en is beëindigd: de Hub kan half geïnstalleerd zijn',
      killed_half: '{tool} is midden in zijn stap beëindigd: de Hub kan half geïnstalleerd zijn',
      remote_timeout:
        '{tool} heeft zijn stap niet binnen {seconds} s afgerond en is beëindigd: de afstandsbediening kan half geïnstalleerd zijn',
      remote_killed_half:
        '{tool} is midden in zijn stap beëindigd: de afstandsbediening kan half geïnstalleerd zijn',
      uncut: 'Niet loskoppelen: dit deel wordt nooit afgebroken, een stop wacht tot het klaar is',
      uncut_ended: 'Het deel dat nooit wordt afgebroken, is klaar',
    },
  },
};

export default nl;

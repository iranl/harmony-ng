import type { InstallerCatalog } from './en';

const de: InstallerCatalog = {
  start: {
    title: 'Harmony-NG auf einem Hub installieren',
    intro:
      'Harmony-NG ersetzt die Software eines Logitech Harmony Hub. Die Original-Firmware wird gesichert und geprüft, bevor Harmony-NG installiert wird.',
    needs: 'Was Sie brauchen',
    need_link: 'Ein USB-Datenkabel oder den Hub im selben Netzwerk wie dieser Computer',
    need_wifi: 'Name und Passwort des WLANs, mit dem sich der Hub verbinden soll',
    need_power: 'Den Hub während der ganzen Installation eingesteckt',
    python: 'Python {version} auf diesem Computer',
    script: 'Installer: {path}',
    script_missing:
      'install_hub.py wurde neben dieser App nicht gefunden. Wählen Sie die Datei im Ordner tools des Harmony-NG-Release.',
    choose_script: 'install_hub.py wählen',
    picked:
      'Diese Datei läuft als Programm auf diesem Computer: Wählen Sie sie nur aus einem Harmony-NG-Release.',
    python_missing:
      'Python 3.13 oder neuer wird benötigt und wurde nicht gefunden. Installieren Sie es von python.org und öffnen Sie diese App erneut.',
    python_too_old:
      'Python {version} ist zu alt. Installieren Sie Python 3.13 oder neuer von python.org und öffnen Sie diese App erneut.',
    begin: 'Starten',
    fresh: 'Gebrauchter Hub: ohne Geräte und Aktivitäten beginnen',
    fresh_hint:
      'Lässt die Logitech-Einrichtung des Vorbesitzers aus Harmony-NG heraus. Vor der ersten Installation wählen: in dieser App nicht rückgängig zu machen.',
    stopped: 'Die Installation wurde angehalten.',
  },
  steps: {
    label: 'Installationsschritte',
    detect: 'Hub finden',
    wifi: 'WLAN',
    root: 'Hub öffnen',
    backup: 'Original-Firmware sichern',
    deploy: 'Harmony-NG installieren',
    kernel6: 'Linux-6.18-System',
    verify: 'Hub prüfen',
  },
  status: {
    waiting: 'Wartet',
    running: 'Läuft',
    percent: '{percent} %',
    done: 'Fertig',
    skipped: 'Übersprungen',
    failed: 'Fehlgeschlagen',
  },
  run: {
    title: 'Harmony-NG wird installiert',
    writing: 'Der Hub wird beschrieben: Lassen Sie ihn eingesteckt.',
    stopping:
      'Wird angehalten. Der laufende Schritt hat bis zu einer Minute zum Aufräumen; das Schreiben des Linux-6.18-Systems wird nie abgebrochen.',
    stopping_quit:
      'Wird angehalten, dann schließt sich die App. Der laufende Schritt hat bis zu einer Minute zum Aufräumen; das Schreiben des Linux-6.18-Systems wird nie abgebrochen.',
    stopping_kill:
      'Wird angehalten. Unter Windows wird der laufende Schritt sofort beendet, ohne aufzuräumen; das Schreiben des Linux-6.18-Systems wird nie abgebrochen.',
    stopping_quit_kill:
      'Wird angehalten, dann schließt sich die App. Unter Windows wird der laufende Schritt sofort beendet, ohne aufzuräumen; das Schreiben des Linux-6.18-Systems wird nie abgebrochen.',
  },
  prompt: {
    submit: 'Weiter',
    yes: 'Ja',
    no: 'Nein',
    choose: 'Wählen Sie eine Option.',
  },
  stop: {
    title: 'Installation anhalten?',
    message:
      'Der Hub wird gerade beschrieben. Wenn Sie jetzt anhalten, kann er halb installiert bleiben: Starten Sie erneut, um fertig zu werden. Die Sicherung der Original-Firmware bleibt erhalten.',
    message_kill:
      'Der Hub wird gerade beschrieben. Unter Windows beendet das Anhalten den laufenden Schritt sofort, ohne aufzuräumen: Der Hub kann halb installiert bleiben, ohne laufendes Harmony-NG, bis Sie erneut starten. Das Schreiben des Linux-6.18-Systems wird nie abgebrochen. Die Sicherung der Originalfirmware bleibt erhalten.',
    confirm: 'Anhalten',
    keep: 'Weiter installieren',
  },
  done: {
    title: 'Harmony-NG ist installiert',
    address: 'Adresse des Hub',
    open_web_ui: 'Weboberfläche öffnen',
    backup: 'Sicherung der Original-Firmware',
    backup_hint: 'Bewahren Sie sie auf: Damit kommt die Original-Firmware wieder auf den Hub.',
    remote_hint:
      'Harmony-NG läuft auch auf den Harmony-Fernbedienungen mit Bildschirm: Installieren Sie jetzt eine oder später über den Startbildschirm.',
  },
  remote: {
    open: 'Fernbedienung installieren',
    title: 'Harmony-NG auf einer Fernbedienung installieren',
    intro:
      'Für Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home und Touch. Jeder Schritt öffnet sich in einem Terminalfenster, in dem er seine Fragen stellt und seinen Fortschritt zeigt.',
    before: 'Bevor Sie beginnen',
    unplug_hub: 'Ziehen Sie das USB-Kabel des Hubs von diesem Computer ab',
    plug_remote:
      'Schließen Sie die Fernbedienung mit einem USB-Datenkabel an ihrem unteren Anschluss an (nicht an der Ladeschale)',
    steps: 'Schritte',
    root: 'Fernbedienung öffnen',
    root_hint:
      'Einmal pro Fernbedienung: gibt diesem Computer Zugriff und sichert ihre Originaldateien.',
    kernel6: 'Linux-6.18-System',
    kernel6_hint:
      'Einmal pro Fernbedienung, nach dem Öffnen: etwa 20 Minuten mit der Sicherung. Die Harmony-NG-Oberfläche läuft darauf.',
    deploy: 'Harmony-NG installieren',
    deploy_hint:
      'Installiert die Oberfläche der Fernbedienung. Erneut ausführen, um sie zu aktualisieren.',
    run: 'Ausführen',
    run_step: 'Ausführen: {step}',
    next_remote:
      'Eine weitere Fernbedienung: Diese abziehen, die nächste anschließen und die Schritte erneut ausführen.',
    opened: '{step} läuft in einem Terminalfenster: Beantworten Sie dort seine Fragen.',
    manual:
      'Es konnte kein Terminalfenster geöffnet werden. Führen Sie diese Befehle in einem Terminal aus:',
    manual_detail: 'Das Terminal meldete: {detail}',
    command: 'Auszuführende Befehle',
    close_terminal:
      'Der Schritt ist beendet. Drücken Sie die Eingabetaste, um dieses Fenster zu schließen.',
    guide: 'Anleitung für Fernbedienungen',
  },
  failed: {
    title: 'Die Installation wurde angehalten',
    step: 'Beim Schritt {step}',
    retry_hint: 'Erneut versuchen startet die Installation neu.',
    invalid_line: 'Der Installer hat eine Zeile gesendet, die diese App nicht lesen kann.',
    unsupported_version:
      'Dieser Installer ist neuer als diese App. Verwenden Sie die App aus demselben Harmony-NG-Release.',
    no_result: 'Der Installer wurde beendet, ohne zu melden, wie die Installation ausging.',
  },
  hub: {
    address: 'Hub-Adresse für den nächsten Lauf: {address}',
    resume:
      'Antwortet der Hub unter dieser Adresse, werden die Schritte, die er schon hat, übersprungen.',
    forget: 'Diese Adresse vergessen',
  },
  log: {
    title: 'Debug-Protokoll',
    filter: 'Anzeigen',
    filter_debug: 'Debug',
    filter_info: 'Info',
    filter_warn: 'Warnungen',
    filter_error: 'Fehler',
    level_debug: 'Debug',
    level_info: 'Info',
    level_warn: 'Warnung',
    level_error: 'Fehler',
    copy: 'Kopieren',
    copied: 'Zeilen kopiert',
    copy_failed: 'Die Zeilen konnten nicht kopiert werden.',
    export: 'Protokoll exportieren',
    file: 'harmony-ng-installation.log',
    saved: 'Protokoll gespeichert unter {path}',
    save_failed: 'Das Protokoll konnte nicht gespeichert werden: {error}',
    empty: 'Noch keine Zeilen.',
    shown: 'Angezeigte Einträge: {shown} von {total}',
  },
  errors: {
    python_missing: 'Python 3.13 oder neuer wurde nicht gefunden.',
    python_too_old: 'Python {version} ist zu alt: Der Installer braucht 3.13 oder neuer.',
    script_missing: '{path} wurde nicht gefunden.',
    busy: 'Eine Installation läuft bereits.',
    spawn: 'Der Installer konnte nicht starten: {detail}',
    unknown: 'Etwas ist schiefgelaufen: {detail}',
  },
};

export default de;

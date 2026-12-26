import type { InstallerCatalog } from './en';

const de: InstallerCatalog = {
  start: {
    repair: 'Ein Hub, der nicht mehr startet',
    repair_hint:
      'Ein Hub mit USB-Wiederherstellung (U-Boot-NG): sein System neu schreiben, über USB oder, bei einem Hub Pro 2400, über das Netzwerk.',
    title: 'Was möchten Sie installieren?',
    intro:
      'Harmony-NG ersetzt die Software des Logitech Harmony Hub und seiner Fernbedienungen mit Bildschirm. Die Originaldateien werden gesichert und geprüft, bevor Harmony-NG installiert wird.',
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
    uboot_ng: 'Auch USB-Wiederherstellung installieren (U-Boot-NG)',
    uboot_ng_hint:
      'Fügt einen Bootloader hinzu, mit dem ein Hub, der nicht mehr startet, über USB repariert werden kann, ohne serielles Kabel. Nur Harmony Hub, nicht der Pro 2400. Optional: Der Hub läuft auch ohne ihn genauso. Damit startet die beim Einschalten gehaltene Pair-Taste die USB-Wiederherstellung statt des Zurücksetzens auf Werkseinstellungen.',
    stopped: 'Die Installation wurde angehalten.',
    network: 'Hubs in Ihrem Netzwerk',
    searching: 'Hubs in Ihrem Netzwerk werden gesucht…',
    none_found: 'Kein Hub hat in Ihrem Netzwerk geantwortet.',
    search_again: 'Erneut suchen',
    address: 'Hub nicht in der Liste? Seine IP-Adresse',
    address_hint:
      'Für einen Hub in einem anderen Netzwerk oder VLAN, das die Suche nicht erreicht.',
    address_use: 'Diese Adresse verwenden',
    address_invalid: 'Geben Sie eine IP-Adresse wie 192.168.1.20 oder einen Hostnamen ein.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Original-Firmware · {address}',
    hub_stock_version: 'Original-Firmware {version} · {address}',
    update: 'Über das Netzwerk aktualisieren',
    update_hub: '{name} über das Netzwerk aktualisieren',
    install: 'Installieren',
    install_hub: 'Harmony-NG auf {name} installieren',
    usb: 'Ein Hub über USB',
    remote: 'Eine Fernbedienung',
    remote_hint:
      'Eine Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home oder Touch, auch für einen früher installierten Hub',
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
  steps_remote: {
    detect: 'Fernbedienung finden',
    root: 'Fernbedienung öffnen',
    backup: 'Originaldateien sichern',
    kernel6: 'Linux-6.18-System',
    deploy: 'Oberfläche der Fernbedienung installieren',
    verify: 'Fernbedienung prüfen',
    network: 'USB-Netzwerk',
  },
  status: {
    waiting: 'Wartet',
    running: 'Läuft',
    percent: '{percent} %',
    done: 'Fertig',
    skipped: 'Übersprungen',
    failed: 'Fehlgeschlagen',
  },
  progress: {
    amount: '{done} von {total}',
    stalled: 'seit {time} keine Daten',
    left: 'noch etwa {time}',
    left_soon: 'noch weniger als eine Minute',
    waited: '{elapsed} von höchstens {limit}',
  },
  run: {
    title_recovery: 'Der Hub wird repariert',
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
    writing_remote: 'Die Fernbedienung wird beschrieben: Lassen Sie sie am USB-Kabel.',
    uncut:
      'Das Linux-6.18-System wird geschrieben: Lassen Sie den Hub eingesteckt. Dieser Teil wird nie abgebrochen.',
    uncut_remote:
      'Das Linux-6.18-System wird geschrieben: Lassen Sie die Fernbedienung am USB-Kabel. Dieser Teil wird nie abgebrochen.',
    stopping_uncut:
      'Wird beendet, sobald das Linux-6.18-System geschrieben ist: Lassen Sie das Gerät bis dahin eingesteckt.',
    slow_link:
      'Die USB-Verbindung ist langsam ({rate} KB/s): Eine Sicherung kann eine Stunde dauern. Stecken Sie das Kabel direkt in einen Anschluss des Computers, nicht in einen Hub, ein Dock oder einen Monitor, oder probieren Sie ein anderes Datenkabel.',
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
    message_remote:
      'Die Fernbedienung wird beschrieben. Ein Abbruch jetzt kann sie halb installiert lassen: Starten Sie erneut, um fertig zu werden. Die Sicherung ihrer Originaldateien bleibt erhalten.',
    message_kill_remote:
      'Die Fernbedienung wird beschrieben. Unter Windows beendet ein Abbruch den laufenden Schritt sofort, ohne aufzuräumen: Die Fernbedienung kann halb installiert bleiben, bis Sie erneut starten. Das Schreiben des Linux-6.18-Systems wird nie abgebrochen. Die Sicherung ihrer Originaldateien bleibt erhalten.',
    message_uncut:
      'Das Linux-6.18-System wird geschrieben. Ein Abbruch könnte den Hub am Starten hindern, daher endet die Installation erst nach diesem Teil, in wenigen Minuten. Lassen Sie den Hub bis dahin eingesteckt.',
    message_uncut_remote:
      'Das Linux-6.18-System wird geschrieben. Ein Abbruch könnte die Fernbedienung am Starten hindern, daher endet die Installation erst nach diesem Teil, in wenigen Minuten. Lassen Sie die Fernbedienung bis dahin am USB-Kabel.',
    confirm_uncut: 'Nach diesem Teil beenden',
  },
  done: {
    recovery_title: 'Der Hub ist repariert',
    recovery_hint:
      'Der Hub läuft mit dem Linux-6.18-System dieser Version, mit seinen Einstellungen. Bei einem Hub, dessen Installation oder Rückkehr abgebrochen wurde, muss dieses Werkzeug erneut laufen. Seine Weboberfläche kann eine Minute brauchen, bis sie antwortet.',
    recovery_remote_title: 'Die Fernbedienung ist repariert',
    recovery_remote_hint: 'Die Fernbedienung läuft wieder mit Harmony-NG, mit ihren Einstellungen.',
    title: 'Harmony-NG ist installiert',
    address: 'Adresse des Hub',
    open_web_ui: 'Weboberfläche öffnen',
    backup: 'Sicherung der Original-Firmware',
    backup_hint: 'Bewahren Sie sie auf: Damit kommt die Original-Firmware wieder auf den Hub.',
    remote_hint:
      'Harmony-NG läuft auch auf den Harmony-Fernbedienungen mit Bildschirm: Installieren Sie jetzt eine oder später über den Startbildschirm.',
    remote_title: 'Fernbedienung bereit',
    remote_backup: 'Sicherung der Originaldateien der Fernbedienung',
    remote_backup_hint:
      'Bewahren Sie sie auf: Damit kommen die Originaldateien wieder auf die Fernbedienung.',
    another: 'Weitere Fernbedienung',
    another_hint:
      'Eine weitere Fernbedienung: diese abstecken, die nächste anstecken und dann installieren.',
    remote_ui: 'Oberfläche der Fernbedienung (remote_ui)',
    paired: 'Mit dem Hub gekoppelt',
    unpaired: 'Noch nicht mit einem Hub gekoppelt',
    unpaired_hint:
      'Öffnen Sie auf der Fernbedienung Settings > System > RF Pairing & Link > Start Pairing to Hub und klicken Sie dann innerhalb von 30 Sekunden in der Web-App des Hub auf Koppeln (Einstellungen > Fernbedienungen).',
    finish: 'Fertig',
    no_rollback:
      'Die Sicherung wurde übersprungen: Ohne sie gibt es auf diesem Hub keinen Weg zurück zur Firmware von Logitech.',
    no_rollback_remote:
      'Eine Sicherung wurde übersprungen: Ohne sie gibt es keinen Weg zurück zur Originalfirmware dieser Fernbedienung.',
  },
  remote: {
    open: 'Fernbedienung installieren',
    title: 'Fernbedienung anstecken',
    intro:
      'Für die Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home und Touch. Sobald sie angesteckt ist, führt die Installation ihre Schritte nacheinander in diesem Fenster aus.',
    before: 'Bevor Sie beginnen',
    unplug_hub: 'Ziehen Sie das USB-Kabel des Hubs von diesem Computer ab',
    plug_remote:
      'Schließen Sie die Fernbedienung mit einem USB-Datenkabel an ihrem unteren Anschluss an (nicht an der Ladeschale)',
    steps: 'Schritte',
    root_hint:
      'Eine Fernbedienung mit Original-Firmware, einmal: gibt diesem Computer Zugriff und sichert ihre Originaldateien.',
    kernel6_hint:
      'Das System, auf dem die Harmony-NG-Oberfläche läuft: beim ersten Mal 10 bis 40 Minuten mit der Sicherung; mit jeder neuen Version aktualisiert.',
    deploy_hint: 'Die Oberfläche der Fernbedienung, mit jeder neuen Version aktualisiert.',
    next_remote:
      'Eine weitere Fernbedienung: diese abstecken, die nächste anstecken und erneut starten. Installieren Sie mit jeder neuen Harmony-NG-Version jede Fernbedienung erneut: Schritte, die sie schon hat, werden übersprungen.',
    no_answer:
      'Eine mit einer älteren Version eingerichtete Fernbedienung antwortet nach dem erneuten Anstecken eventuell nicht: Starten Sie sie mit eingestecktem USB-Kabel neu und starten Sie dann erneut.',
    guide: 'Anleitung für Fernbedienungen',
    start: 'Auf dieser Fernbedienung installieren',
    stopped: 'Die Installation der Fernbedienung wurde angehalten.',
    plug_direct:
      'Direkt in einen Anschluss des Computers: Ein Hub, Dock oder Monitor kann die Sicherung stark verlangsamen',
  },
  recovery: {
    open: 'Reparieren',
    title: 'Einen Hub in der USB-Wiederherstellung reparieren',
    intro:
      'Für einen Hub mit USB-Wiederherstellung (U-Boot-NG), der nicht mehr startet. Das Linux-6.18-System dieses Releases wird neu geschrieben; Einstellungen, Geräte und Aktivitäten bleiben erhalten.',
    before: 'Bevor Sie beginnen',
    enter:
      'Trennen Sie den Hub. Halten Sie Pair gedrückt, während Sie ihn mit einem USB-Datenkabel an diesen Computer anschließen, bis seine Leuchte gelb wird.',
    auto: 'Ein Hub, der sich immer wieder selbst neu startet, wechselt nach sieben Versuchen von selbst in die USB-Wiederherstellung: Seine Leuchte ist gelb. Ein Hub, der hängt oder vom Strom getrennt wurde, nicht: Verwenden Sie Pair.',
    pro: 'Ein Hub Pro 2400 wird über das Netzwerk repariert: verbinden Sie ihn per Ethernet mit diesem Netzwerk.',
    remote:
      'Eine Bildschirm-Fernbedienung mit USB-Wiederherstellung wird über USB repariert: Schließen Sie sie an diesen Computer an und halten Sie beim Start OK und Stumm gedrückt, bis ihr Bildschirm das Fastboot-Band zeigt. Eine Fernbedienung, deren System nicht startet, zeigt es von selbst.',
    steps: 'Schritte',
    kernel6_hint: 'Der Kernel und das Root-Dateisystem dieses Releases.',
    verify_hint: 'Der Hub startet sein System neu.',
    start: 'Diesen Hub reparieren',
    stopped: 'Die Reparatur wurde abgebrochen.',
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
  backup: {
    skip: 'Sicherung überspringen',
    skip_hint_hub:
      'Nur für einen Hub, dessen Originalfirmware Sie schon gesichert haben. Das Installationsprogramm fragt nach, bevor es ohne Sicherung weitermacht.',
    skip_hint_remote:
      'Eine vollständige Sicherung des Systems dieser Fernbedienung auf diesem Computer wird ohnehin weiterverwendet. Gibt es keine, fragt das Installationsprogramm nach, bevor es weitermacht.',
  },
  diagnose: {
    help: 'Etwas funktioniert nicht?',
    hint: 'Die Verbindung zum Hub und zur Fernbedienung prüfen, ohne etwas zu installieren',
    open: 'Diagnose',
    title: 'Diagnose',
    intro:
      'Prüft diesen Computer sowie den Hub und die Fernbedienung, die er erreicht. Auf ihnen wird nichts installiert oder geändert.',
    computer: 'Dieser Computer',
    hub: 'Hub',
    remote: 'Fernbedienung',
    status_ok: 'OK',
    status_warn: 'Beachten',
    status_fail: 'Problem',
    running: 'Prüfung läuft … Bei einer langsamen Verbindung kann das eine Minute dauern.',
    again: 'Erneut prüfen',
    export: 'Bericht exportieren',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Bericht gespeichert unter {path}',
    report_hint:
      'Der Bericht enthält diese Ergebnisse und das Debug-Protokoll, auch das der letzten Installation. Er enthält kein Passwort, nennt aber Ihre Hubs und deren Netzwerkadressen: Lesen Sie ihn, bevor Sie ihn an ein öffentliches Issue anhängen.',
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
  script: {
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'Der OpenSSH-Client wurde nicht gefunden ({missing})',
      ssh_key: 'SSH-Schlüssel {name}',
      no_ssh_key:
        'Kein SSH-Schlüssel von Harmony-NG auf diesem Computer: Die erste Installation legt einen an',
      hub_no_usb: 'Kein Hub an USB',
      hub_usb: 'Hub an USB',
      hub_usb_ng: 'Hub an USB, mit Harmony-NG',
      hubs: 'Im Netzwerk: {names}',
      no_hubs: 'Kein Hub hat im Netzwerk geantwortet',
      remote_no_usb: 'Keine Fernbedienung an USB',
      remote_hid: 'Fernbedienung an USB, Originalfirmware {version}',
      remote_driver:
        'Fernbedienung an USB, aber diesem Computer fehlt der Treiber für ihr USB-Netzwerk',
      remote_usb: 'Fernbedienung an USB, in ihrem USB-Netzwerk',
      remote_address:
        'Der USB-Netzwerkadapter hat nur die Adresse {ip}, mit der die Fernbedienung nicht erreichbar ist',
      address: 'USB-Netzwerkadapter mit der Adresse {ip}',
      ssh_silent:
        '{ip} antwortet nicht über SSH (Originalfirmware noch nicht geöffnet, oder Neustart)',
      ssh_key_changed:
        'Der SSH-Hostschlüssel von {ip} hat sich geändert, seit dieser Computer ihn zuletzt gesehen hat',
      ssh_timeout:
        'Die SSH-Anmeldung bei {ip} wurde nicht rechtzeitig beantwortet: Das Gerät ist vielleicht beschäftigt oder startet neu. In einer Minute erneut prüfen',
      ssh_refused:
        'root kann sich mit dem Schlüssel dieses Computers nicht über SSH bei {ip} anmelden',
      ssh: 'root meldet sich über SSH bei {ip} an',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} MB frei in {folder}',
      no_api: 'Die Dienste von Harmony-NG antworten auf dem Hub nicht',
      channel_update: 'Update-Kanal {channel}: {version} ist verfügbar',
      channel: 'Update-Kanal {channel}: auf dem neuesten Stand',
      plugins_stale: 'Plugins für eine andere Plattform, die nicht starten: {names}',
      plugins: 'Plugins, die zu diesem System passen: {count}',
      no_speed: 'Der Geschwindigkeitstest bekam keine Antwort',
      speed_slow:
        'Langsame USB-Verbindung: {up} KB/s hin, {down} KB/s zurück. Stecken Sie das Kabel direkt in einen Anschluss des Computers (nicht in einen Hub, ein Dock oder einen Monitor) oder probieren Sie ein anderes Datenkabel',
      speed: 'Verbindung: {up} KB/s hin, {down} KB/s zurück',
    },
    detect: {
      recovery_searching:
        'Suche nach einem Hub in der USB-Wiederherstellung, über USB und im Netzwerk',
      recovery_usb: 'Hub in der USB-Wiederherstellung über USB gefunden ({version})',
      recovery_udp: 'Hub Pro 2400 in der Wiederherstellung unter {address} gefunden ({version})',
      recovery_remote: 'Fernbedienung in USB-Wiederherstellung über USB gefunden ({version})',
      looking: 'Hub wird gesucht',
      ssh_system: 'Der Hub unter {ip} antwortet per SSH (Linux-6.18-System)',
      ssh_ng3: 'Der Hub unter {ip} antwortet per SSH (Original-Kernel, Harmony-NG 3.x)',
      ssh_rooted: 'Der Hub unter {ip} antwortet per SSH (Original-Firmware, bereits geöffnet)',
      lan: 'Hub im Netzwerk unter {ip} (noch nicht geöffnet)',
      usb: 'Hub über USB',
      usb_ng: 'Hub über USB mit Harmony-NG; root meldet sich unter {ip} noch nicht per SSH an',
      searching: 'Hubs im Netzwerk werden gesucht',
      remote_looking: 'Fernbedienung an USB wird gesucht',
      remote_ssh_stock: 'Die Fernbedienung antwortet über SSH (Original-Kernel, schon geöffnet)',
      remote_ssh_system: 'Die Fernbedienung antwortet über SSH (Linux-6.18-System)',
      remote_hid: '{model} an USB, Original-Firmware {version}',
      remote_http:
        'Fernbedienung in ihrem USB-Netzwerk mit Original-Firmware (noch nicht geöffnet)',
      remote_network: 'Fernbedienung an USB; ihr USB-Netzwerk antwortet noch nicht',
    },
    network: {
      remote_after_root: 'Das USB-Netzwerk der Fernbedienung kommt, sobald sie geöffnet ist',
      remote_up: 'Die Fernbedienung antwortet unter {ip}',
      remote_waiting: 'Warten auf das USB-Netzwerk der Fernbedienung',
      remote_driver: 'Windows braucht den USB-Netzwerktreiber der Fernbedienung',
      remote_address:
        'Der USB-Netzwerkadapter der Fernbedienung erhält eine Adresse (Windows fragt nach Administratorrechten)',
    },
    wifi: {
      rooted: 'Der Hub ist bereits geöffnet',
      on_network: 'Der Hub ist bereits im Netzwerk',
      harmony_ng: 'Auf dem Hub läuft bereits Harmony-NG',
      settings: 'WLAN-Einstellungen',
      kept: 'Der Hub behält sein WLAN (der nächste Schritt prüft, ob er verbunden ist)',
      set: 'Der nächste Schritt sendet die Einstellungen für „{ssid}“ über USB',
    },
    root: {
      ssh_works: 'Der Root-Zugang per SSH funktioniert bereits',
      rooting: 'Hub wird geöffnet (SSH-Zugang, Sicherung der Original-Firmware)',
      usb_key: 'Ihr SSH-Schlüssel wird über USB installiert',
      done: 'Der Root-Zugang per SSH funktioniert unter {ip}',
      remote_rooting: 'Fernbedienung wird geöffnet (SSH-Zugang, Sicherung ihrer Originaldateien)',
    },
    backup: {
      ng3: 'Auf dem Hub läuft nicht mehr die Original-Firmware: Harmony-NG ist installiert',
      system:
        'Auf dem Hub läuft nicht mehr die Original-Firmware: Er läuft mit dem Linux-6.18-System',
      earlier: 'Früher erstellt: {path}',
      saving: '/cache und /data werden gesichert',
      saved: 'Gespeichert und geprüft: {path}',
      remote_system: 'Auf der Fernbedienung läuft schon das Linux-6.18-System',
      remote_saving: '/data, /opt/luadraws und /etc der Fernbedienung werden gesichert',
      skipped_none: 'Übersprungen: Auf diesem Computer gibt es keine Sicherung, um zurückzukehren',
    },
    kernel6: {
      recovery_writing: 'Das Linux-6.18-System dieses Releases wird geschrieben',
      recovery_kernel: 'Der Kernel wird geschrieben',
      recovery_root: 'Das Root-Dateisystem wird geschrieben',
      recovery_linux: 'Kernel der Fernbedienung wird geschrieben',
      recovery_remote_done: 'Der Kernel der Fernbedienung ist geschrieben',
      recovery_done: 'Kernel und Root-Dateisystem sind geschrieben',
      kept: 'Der Hub behält sein Linux-6.18-System',
      moved: 'Auf dem Hub läuft das Linux-6.18-System (von {old} nach {new} gewechselt)',
      switching: 'Wechsel zum Linux-6.18-System',
      updating: 'Das Linux-6.18-System wird aktualisiert',
      unchanged: 'Der Hub hat diesen Kernel und dieses Root-Dateisystem bereits',
      done: 'Der Hub läuft mit dem Linux-6.18-System',
      uboot_ng: 'Der Hub läuft mit dem Linux-6.18-System, mit USB-Wiederherstellung (U-Boot-NG)',
      uboot_ng_refused:
        'Der Hub läuft mit dem Linux-6.18-System; die USB-Wiederherstellung (U-Boot-NG) wurde nicht installiert, es wurde nichts geschrieben',
      remote_kept: 'Die Fernbedienung behält ihr Linux-6.18-System',
      remote_preparing: 'Was der Wechsel braucht, wird auf dem Original-Kernel installiert',
      remote_done: 'Auf der Fernbedienung läuft das Linux-6.18-System',
      remote_unchanged: 'Die Fernbedienung hat diesen Kernel und dieses Root-Dateisystem bereits',
    },
    deploy: {
      deploying: 'Harmony-NG wird installiert',
      done: 'Harmony-NG installiert',
    },
    verify: {
      recovery_starting: 'Der Hub wird gestartet',
      recovery_done: 'Der Hub hat sein System gestartet',
      recovery_remote_starting: 'Fernbedienung wird gestartet',
      recovery_remote_done: 'Die Fernbedienung hat ihr System gestartet',
      checking: 'Dienste und Weboberfläche werden geprüft',
      moved: 'Der Hub ist nach der Installation von {old} nach {new} gewechselt',
      done: 'Die Dienste laufen und die Weboberfläche antwortet',
      plugins: 'Plugins werden für dieses System aktualisiert: {count}',
      done_plugins:
        'Die Dienste laufen und die Weboberfläche antwortet. Aktualisieren Sie diese Plugins unter Einstellungen, Plugins: {names}',
      done_plugins_unchecked:
        'Die Dienste laufen und die Weboberfläche antwortet. Die Plugins konnten nicht geprüft werden: sehen Sie unter Einstellungen, Plugins nach.',
      remote_checking: 'Es wird geprüft, ob die Oberfläche der Fernbedienung läuft',
      remote_paired:
        'Die Oberfläche der Fernbedienung {version} läuft; die Fernbedienung ist mit einem Hub gekoppelt',
      remote_unpaired:
        'Die Oberfläche der Fernbedienung {version} läuft; die Fernbedienung ist noch nicht mit einem Hub gekoppelt',
    },
    prompt: {
      host_key:
        'Der SSH-Hostschlüssel von {ip} hat sich geändert (Hub erneut geöffnet, zurückgesetzt oder ersetzt?). Den alten Schlüssel vergessen und dem neuen vertrauen?',
      hub_ip: 'Die IP-Adresse des Hubs in Ihrem Netzwerk',
      method: 'Wie ist der Hub verbunden?',
      method_usb: 'USB-Kabel (Harmony Hub)',
      method_lan: 'Nur Netzwerk (Harmony Pro 2400 oder ein Hub, den USB nicht sieht)',
      wifi_setup:
        'Das WLAN des Hubs jetzt einstellen? (Nein: Er ist bereits in Ihrem 2,4-GHz-Netzwerk)',
      wifi_ssid: 'Name des WLAN-Netzwerks (2,4 GHz)',
      wifi_ssid_empty: 'Der Netzwerkname darf nicht leer sein. Name des WLAN-Netzwerks (2,4 GHz)',
      wifi_password: 'WLAN-Passwort für „{ssid}“',
      root_wifi_ssid: 'Name des WLAN-Netzwerks (2,4 GHz)',
      root_wifi_password: 'WLAN-Passwort für „{ssid}“',
      battery:
        'Wird der Hub über eine akkugestützte Quelle versorgt (Powerbank, Laptop)? Ein Stromausfall, während der Kernel geschrieben wird, kann ihn unbrauchbar machen.',
      battery_stock:
        'Wird der Hub über eine akkugestützte Quelle versorgt (Powerbank, Laptop)? Ein Stromausfall, während der Kernel geschrieben wird, kann ihn unbrauchbar machen. Alles in /cache wird gelöscht (das Linux-6.18-System legt es neu an; die Installation stellt danach die Dateien von Harmony-NG wieder her).',
      battery_old_layout:
        'Wird der Hub über eine akkugestützte Quelle versorgt (Powerbank, Laptop)? Ein Stromausfall, während der Kernel geschrieben wird, kann ihn unbrauchbar machen. Alles in /cache außer den Boot-Flags wird gelöscht (die Installation stellt danach die Dateien von Harmony-NG wieder her).',
      firmware_update:
        'Die Firmware ist nicht die neueste. Zuerst die neueste offizielle Firmware ({version}) herunterladen und installieren?',
      icons:
        '{file} wurde nicht gefunden. Jetzt erstellen (etwa 1.350 Geräte- und Aktivitätssymbole, aus einer Fernbedienungssicherung auf diesem Computer, falls vorhanden, sonst aus der Fernbedienungs-Firmware von Logitech)?',
      fallback_wifi_ssid: 'Name des Ersatz-WLANs (leer lassen zum Überspringen, nur Ethernet)',
      fallback_wifi_password: 'Passwort des Ersatz-WLANs (leer für ein offenes Netzwerk)',
      method_update: '{name} unter {address} über das Netzwerk aktualisieren (Harmony-NG)',
      method_install: 'Auf {name} unter {address} installieren (Original-Firmware)',
      remote_driver:
        'Den USB-Netzwerktreiber für die Fernbedienung jetzt installieren? Windows fragt nach Administratorrechten.',
      remote_switch:
        'Die Fernbedienung startet mit dem Linux-6.18-System neu. Lassen Sie sie geladen und am USB-Kabel, bis sie zurück ist (10 bis 40 Minuten mit ihrer Sicherung). Fortfahren?',
    },
    error: {
      recovery_not_found:
        'Innerhalb von {limit} s wurde kein Hub in der USB-Wiederherstellung gefunden.',
      recovery_several: 'Es wurden {count} Hubs in der USB-Wiederherstellung gefunden.',
      recovery_images: 'Das Linux-6.18-System dieses Releases ist nicht verwendbar: {detail}',
      recovery_usb_access:
        'Der Hub in der USB-Wiederherstellung kann nicht geöffnet werden: {detail}',
      recovery_not_hub:
        'Das Gerät im Fastboot-Modus ist kein Hub in der USB-Wiederherstellung ({version}): Es wurde nichts geschrieben.',
      recovery_device: 'Der Hub in der USB-Wiederherstellung antwortet nicht mehr: {detail}',
      recovery_write: 'Schreiben von {part} fehlgeschlagen: {detail}',
      recovery_no_start: 'Der Hub hat sein System nicht innerhalb von {limit} s gestartet.',
      recovery_remote_no_start:
        'Die Fernbedienung hat ihr System nicht innerhalb von {limit} s gestartet.',
      host_key_changed: 'Der SSH-Hostschlüssel von {ip} hat sich geändert.',
      unknown_kernel: '{ip} läuft mit dem Kernel {release}: kein Harmony Hub.',
      no_address: 'Es wurde keine Hub-Adresse angegeben.',
      root_failed:
        'Das Öffnen des Hubs wurde abgebrochen (Exit-Code {status}); siehe Debug-Protokoll.',
      no_ssh: 'Der Hub wurde geöffnet, aber root meldet sich unter {ip} nicht per SSH an.',
      no_ssh_usb_key:
        'Der SSH-Schlüssel wurde über USB installiert, aber root meldet sich unter {ip} nicht per SSH an.',
      usb_network:
        'Auf dem Hub über USB läuft Harmony-NG, aber SSH antwortet weder in seinem USB-Netzwerk ({ip}) noch über WLAN.',
      ssh_key: 'Kein SSH-Schlüssel zum Installieren über USB: {error}',
      usb_key_failed:
        'Der Hub hat über USB keinen SSH-Schlüssel angenommen (Exit-Code {status}); siehe Debug-Protokoll.',
      backup_failed:
        'Keine geprüfte Sicherung der Original-Firmware: Es wird nichts mehr auf den Hub geschrieben.',
      kernel6_required:
        'Dieses Harmony-NG braucht das Linux-6.18-System; der Hub läuft mit dem Original-Kernel.',
      kernel6_failed:
        'Das Schreiben des Linux-6.18-Systems wurde abgebrochen (Exit-Code {status}); siehe Debug-Protokoll.',
      deploy_missing: 'deploy_hub.py wurde neben dem Installationsprogramm nicht gefunden.',
      deploy_failed:
        'Die Installation von Harmony-NG wurde abgebrochen (Exit-Code {status}); siehe Debug-Protokoll.',
      verify_ssh: 'SSH zu {ip} ist fehlgeschlagen: Die Dienste konnten nicht geprüft werden.',
      verify_daemon: 'hub_daemon läuft nicht auf dem Hub.',
      verify_web: 'Die Weboberfläche antwortet nicht unter {ip}:{port}.',
      internal: 'Unerwarteter Fehler: {error}',
      no_ssh_client: 'Der OpenSSH-Client wurde nicht gefunden ({missing}).',
      known_hosts: 'Die known_hosts-Datei von SSH ist nicht verwendbar: {problem}',
      cancelled: 'Abgebrochen: Es wurde nichts weiter getan.',
      cancelled_stop: 'Abgebrochen: {stop}.',
      interrupted: 'Unterbrochen.',
      interrupted_stop: 'Unterbrochen: {stop}.',
      interrupted_step: 'Unterbrochen',
      ng_no_ssh:
        'Auf {name} unter {ip} läuft Harmony-NG, aber root meldet sich von diesem Computer aus nicht per SSH an.',
      remote_unknown_kernel:
        'Das Gerät unter {ip} läuft mit Kernel {release}: keine Harmony-Fernbedienung.',
      remote_tool_missing: '{tool} wurde neben dem Installationsprogramm nicht gefunden.',
      remote_driver: 'Das USB-Netzwerk der Fernbedienung hat auf diesem Computer keinen Treiber.',
      remote_no_ssh:
        'Die Fernbedienung antwortet über SSH, aber root meldet sich mit dem Schlüssel dieses Computers nicht an.',
      remote_address:
        'Der USB-Netzwerkadapter der Fernbedienung hat keine Adresse im Netzwerk der Fernbedienung.',
      remote_ssh_silent: 'Die Fernbedienung ist unter {ip} da, aber ihr SSH antwortet nicht.',
      remote_no_answer:
        'Das USB-Netzwerk der Fernbedienung ist da, aber die Fernbedienung antwortet unter {ip} nicht.',
      remote_usb_access: '{details}',
      remote_none: 'An USB wurde keine Fernbedienung gefunden.',
      remote_root_failed:
        'Das Öffnen der Fernbedienung wurde beendet (Exit-Status {status}); siehe Debug-Protokoll.',
      remote_no_ssh_after_root:
        'Die Fernbedienung wurde geöffnet, aber root meldet sich unter {ip} nicht über SSH an.',
      remote_backup_failed:
        'Keine geprüfte Sicherung der Fernbedienung: Es wird nichts mehr auf sie geschrieben.',
      remote_kernel6_required:
        'Dieses Harmony-NG braucht das Linux-6.18-System; auf der Fernbedienung läuft der Original-Kernel.',
      remote_deploy_failed:
        'Die Installation von Harmony-NG auf der Fernbedienung wurde beendet (Exit-Status {status}); siehe Debug-Protokoll.',
      remote_kernel6_failed:
        'Das Schreiben des Linux-6.18-Systems auf die Fernbedienung wurde beendet (Exit-Status {status}); siehe Debug-Protokoll.',
      remote_verify_ssh:
        'SSH zur Fernbedienung fehlgeschlagen: Ihre Oberfläche konnte nicht geprüft werden.',
      remote_verify_ui: 'Die Oberfläche der Fernbedienung (remote_ui) läuft nicht.',
      remote_verify_version: 'Die Oberfläche der Fernbedienung ist nicht die dieser Version.',
      remote_hub_on_usb: 'An USB ist ein Harmony Hub, keine Fernbedienung.',
    },
    hint: {
      recovery_not_found:
        'Halten Sie Pair gedrückt, während Sie den Hub anschließen, bis seine Leuchte gelb wird, und starten Sie erneut. Ein Hub Pro 2400 muss per Ethernet in diesem Netzwerk sein.',
      recovery_several: 'Schließen Sie nur den zu reparierenden Hub an und starten Sie erneut.',
      recovery_images: 'Verwenden Sie den Installer eines vollständigen Harmony-NG-Releases.',
      recovery_usb_access:
        'Installieren Sie unter Linux die udev-Regel des Releases (tools/udev/60-harmony.rules), schließen Sie den Hub erneut an und starten Sie erneut.',
      recovery_not_hub:
        'Trennen Sie andere Geräte im Fastboot-Modus, etwa ein Telefon, und starten Sie erneut.',
      recovery_device:
        'Lassen Sie den Hub angeschlossen: Er bleibt in der USB-Wiederherstellung, bis ein System geschrieben ist. Starten Sie erneut; ist seine Leuchte aus, halten Sie beim Anschließen Pair gedrückt.',
      recovery_write:
        'Lassen Sie den Hub angeschlossen und starten Sie erneut: Er bleibt in der USB-Wiederherstellung, bis ein System geschrieben ist.',
      recovery_no_start:
        'Ist seine Leuchte gelb, ist er wieder in der USB-Wiederherstellung: Starten Sie erneut und senden Sie das exportierte Protokoll, falls es wieder passiert.',
      recovery_remote_no_start:
        'Zeigt sie das Logo mit dem Fastboot-Band, ist sie wieder in der USB-Wiederherstellung: Starten Sie erneut und senden Sie das exportierte Protokoll, wenn es wieder passiert.',
      host_key_changed:
        'Prüfen Sie, ob {ip} Ihr Hub ist, starten Sie dann die Installation erneut und akzeptieren Sie den neuen Schlüssel.',
      check_address: 'Prüfen Sie die Adresse des Hubs.',
      enter_address: 'Geben Sie die Adresse des Hubs ein.',
      root_failed:
        'Beheben Sie die im Debug-Protokoll genannte Ursache und starten Sie die Installation erneut.',
      no_ssh:
        'Prüfen Sie, ob {ip} die Adresse des Hubs ist, und starten Sie die Installation erneut.',
      usb_network:
        'Ziehen Sie das USB-Kabel ab, stecken Sie es wieder ein und warten Sie eine Minute: Dieser Computer muss einen Netzwerkadapter für den Hub einrichten (Adresse 192.168.7.2). Starten Sie dann die Installation erneut.',
      ssh_key:
        'Beheben Sie das Problem mit dem genannten Schlüssel und starten Sie die Installation erneut.',
      usb_key_failed:
        'Wenn das Debug-Protokoll meldet, dass der Hub bereits einen Schlüssel hat, oder auf dem Hub Harmony-NG 3.x läuft (das über USB keinen Schlüssel annimmt), kopieren Sie den Schlüssel, mit dem der Hub geöffnet wurde (die harmony_owner_-Dateien im .ssh-Ordner des Computers, der ihn geöffnet hat), in den .ssh-Ordner dieses Computers und starten Sie die Installation erneut.',
      backup_failed:
        'Beheben Sie die im Debug-Protokoll genannte Ursache und starten Sie die Installation erneut.',
      kernel6_required: 'Starten Sie die Installation erneut mit dem Linux-6.18-System.',
      deploy_missing: 'Verwenden Sie das Installationsprogramm eines vollständigen Release-Pakets.',
      verify_ssh:
        'Warten Sie, bis der Hub wieder erreichbar ist, und öffnen Sie dann die Weboberfläche im Browser.',
      verify_daemon: 'Sehen Sie sich /tmp/harmony-init.log auf dem Hub an.',
      verify_web:
        'Warten Sie eine Minute und öffnen Sie sie im Browser; sehen Sie sich /tmp/harmony-init.log auf dem Hub an.',
      kernel_write:
        'Lesen Sie die letzten Zeilen des Debug-Protokolls: Steht dort, dass das Schreiben des Kernels fehlgeschlagen ist, starten Sie den Hub nicht neu und starten Sie die Installation sofort erneut.',
      resume:
        'Starten Sie die Installation erneut: Sie prüft den Hub und überspringt die bereits erledigten Schritte.',
      run_again: 'Starten Sie die Installation erneut.',
      no_ssh_client:
        'Installieren Sie den OpenSSH-Client (Windows: Einstellungen > Optionale Features > OpenSSH-Client) und starten Sie die Installation erneut.',
      known_hosts: 'Korrigieren Sie den Eigentümer der genannten Datei.',
      ng_no_ssh:
        'Führen Sie die Installation auf dem Computer aus, der Harmony-NG auf diesem Hub installiert hat: Er hat den SSH-Schlüssel des Hubs. Wenn der Hub gerade neu gestartet ist, warten Sie eine Minute und versuchen Sie es erneut.',
      remote_kernel_write:
        'Lesen Sie die letzten Zeilen des Debug-Protokolls: Wenn dort steht, dass das Schreiben des Kernels fehlgeschlagen ist, starten Sie die Fernbedienung nicht neu und führen Sie die Installation sofort erneut aus.',
      remote_resume:
        'Führen Sie die Installation erneut aus: Sie prüft die Fernbedienung und überspringt die schon erledigten Schritte.',
      remote_driver:
        'Installieren Sie den Treiber (Windows fragt nach Administratorrechten) und führen Sie die Installation dann erneut aus.',
      remote_driver_manual:
        'Windows konnte den Treiber für das USB-Netzwerk der Fernbedienung nicht selbst installieren. Klicken Sie im Geräte-Manager mit der rechten Maustaste auf die Fernbedienung (ein serielles USB-Gerät oder COM-Anschluss, oder ein Gerät mit Warnzeichen), dann Treiber aktualisieren > Auf meinem Computer nach Treibern suchen > Aus einer Liste verfügbarer Treiber auf meinem Computer auswählen > Netzwerkadapter > Microsoft > Remote NDIS Compatible Device, und bestätigen Sie. Fehlt Netzwerkadapter in der Liste, wählen Sie Datenträger und öffnen C:\\Windows\\INF\\netrndis.inf. Führen Sie die Installation dann erneut aus.',
      remote_no_ssh:
        'Führen Sie die Installation auf dem Computer aus, der diese Fernbedienung geöffnet hat: Er hat ihren SSH-Schlüssel.',
      remote_address_windows:
        'Führen Sie die Installation erneut aus und erlauben Sie die Änderung, wenn Windows nach Administratorrechten fragt: Nur dieser Adapter erhält eine Adresse.',
      remote_address_command:
        'Geben Sie ihm in einem Terminal eine Adresse und führen Sie die Installation dann erneut aus: {command}',
      remote_ssh_silent:
        'Starten Sie die Fernbedienung mit eingestecktem USB-Kabel neu und führen Sie die Installation dann erneut aus: Mit dem Original-Kernel startet SSH über USB nur, wenn die Fernbedienung mit eingestecktem Kabel startet.',
      remote_no_answer:
        'Starten Sie die Fernbedienung mit eingestecktem USB-Kabel neu (eine mit einer älteren Version eingerichtete Fernbedienung gibt diesem Computer bis dahin eventuell keine Adresse) und führen Sie die Installation dann erneut aus.',
      remote_no_answer_windows:
        'Starten Sie die Fernbedienung mit eingestecktem USB-Kabel neu (eine mit einer älteren Version eingerichtete Fernbedienung gibt diesem Computer bis dahin eventuell keine Adresse) und führen Sie die Installation dann erneut aus. Antwortet sie weiterhin nicht, installieren Sie den USB-Netzwerktreiber der Fernbedienung erneut (tools/setup_remote_driver.ps1, als Administrator): Er gibt dem Adapter eine Adresse.',
      remote_usb_access:
        'Geben Sie diesem Computer Zugriff auf die Fernbedienung (unter Linux die udev-Regel aus der Anleitung für Fernbedienungen) und führen Sie die Installation dann erneut aus.',
      remote_plug:
        'Stecken Sie die Fernbedienung mit einem USB-Datenkabel an ihrem unteren Anschluss an (nicht an der Ladeschale), schalten Sie sie ein und führen Sie die Installation dann erneut aus.',
      remote_restart:
        'Starten Sie die Fernbedienung mit eingestecktem USB-Kabel neu und führen Sie die Installation dann erneut aus.',
      remote_hub_on_usb:
        'Stecken Sie das USB-Kabel des Hub ab, stecken Sie die Fernbedienung mit einem USB-Datenkabel an ihrem unteren Anschluss an und führen Sie die Installation dann erneut aus.',
    },
    stop: {
      killed: '{tool} wurde mitten in seinem Schritt beendet',
      killed_restarted:
        '{tool} wurde mitten in seinem Schritt beendet; die Dienste des Hubs wurden neu gestartet',
      killed_not_restarted:
        '{tool} wurde mitten in seinem Schritt beendet; die Dienste des Hubs konnten nicht neu gestartet werden: Führen Sie /data/harmony/init.sh start auf {ip} aus',
      ended: '{tool} wurde mitten in seinem Schritt angehalten und hat ihn abgeschlossen',
      timeout:
        '{tool} hat seinen Schritt nicht innerhalb von {seconds} s abgeschlossen und wurde beendet: Der Hub ist womöglich nur halb installiert',
      killed_half:
        '{tool} wurde mitten in seinem Schritt beendet: Der Hub ist womöglich nur halb installiert',
      remote_timeout:
        '{tool} hat seinen Schritt nicht innerhalb von {seconds} s beendet und wurde beendet: Die Fernbedienung ist eventuell halb installiert',
      remote_killed_half:
        '{tool} wurde mitten in seinem Schritt beendet: Die Fernbedienung ist eventuell halb installiert',
      uncut: 'Nicht ausstecken: Dieser Teil wird nie abgebrochen, ein Abbruch wartet auf sein Ende',
      uncut_ended: 'Der Teil, der nie abgebrochen wird, ist beendet',
    },
  },
};

export default de;

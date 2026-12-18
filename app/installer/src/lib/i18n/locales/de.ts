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
    network: 'Hubs in Ihrem Netzwerk',
    searching: 'Hubs in Ihrem Netzwerk werden gesucht…',
    none_found: 'Kein Hub hat in Ihrem Netzwerk geantwortet.',
    search_again: 'Erneut suchen',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Original-Firmware · {address}',
    hub_stock_version: 'Original-Firmware {version} · {address}',
    update: 'Über das Netzwerk aktualisieren',
    update_hub: '{name} über das Netzwerk aktualisieren',
    install: 'Installieren',
    install_hub: 'Harmony-NG auf {name} installieren',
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
      'Nach dem Öffnen der Fernbedienung und erneut mit jeder neuen Harmony-NG-Version: etwa 20 Minuten mit der Sicherung. Die Harmony-NG-Oberfläche läuft darauf.',
    deploy: 'Harmony-NG installieren',
    deploy_hint:
      'Installiert die Oberfläche der Fernbedienung. Mit jeder neuen Version erneut ausführen, nach dem Linux-6.18-System.',
    run: 'Ausführen',
    run_step: 'Ausführen: {step}',
    next_remote:
      'Eine weitere Fernbedienung: Diese abziehen, die nächste anschließen und die Schritte erneut ausführen.',
    no_answer:
      'Eine mit einer älteren Version eingerichtete Fernbedienung antwortet nach dem erneuten Anschließen eventuell nicht: Starten Sie sie bei eingestecktem USB-Kabel neu und führen Sie den Schritt dann erneut aus.',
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
  script: {
    detect: {
      looking: 'Hub wird gesucht',
      ssh_system: 'Der Hub unter {ip} antwortet per SSH (Linux-6.18-System)',
      ssh_ng3: 'Der Hub unter {ip} antwortet per SSH (Original-Kernel, Harmony-NG 3.x)',
      ssh_rooted: 'Der Hub unter {ip} antwortet per SSH (Original-Firmware, bereits geöffnet)',
      lan: 'Hub im Netzwerk unter {ip} (noch nicht geöffnet)',
      usb: 'Hub über USB',
      usb_ng: 'Hub über USB mit Harmony-NG; root meldet sich unter {ip} noch nicht per SSH an',
      searching: 'Hubs im Netzwerk werden gesucht',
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
    },
    backup: {
      ng3: 'Auf dem Hub läuft nicht mehr die Original-Firmware: Harmony-NG ist installiert',
      system:
        'Auf dem Hub läuft nicht mehr die Original-Firmware: Er läuft mit dem Linux-6.18-System',
      earlier: 'Früher erstellt: {path}',
      saving: '/cache und /data werden gesichert',
      saved: 'Gespeichert und geprüft: {path}',
    },
    kernel6: {
      kept: 'Der Hub behält sein Linux-6.18-System',
      switching: 'Wechsel zum Linux-6.18-System',
      updating: 'Das Linux-6.18-System wird aktualisiert',
      unchanged: 'Der Hub hat diesen Kernel und dieses Root-Dateisystem bereits',
      done: 'Der Hub läuft mit dem Linux-6.18-System',
    },
    deploy: {
      deploying: 'Harmony-NG wird installiert',
      done: 'Harmony-NG installiert',
    },
    verify: {
      checking: 'Dienste und Weboberfläche werden geprüft',
      done: 'Die Dienste laufen und die Weboberfläche antwortet',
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
        'Die Firmware des Hubs ist nicht die neueste. Zuerst die neueste offizielle Firmware ({version}) herunterladen und installieren?',
      icons:
        '{file} wurde nicht gefunden. Jetzt erstellen (etwa 1.350 Geräte- und Aktivitätssymbole, aus einer Fernbedienungssicherung auf diesem Computer, falls vorhanden, sonst aus der Fernbedienungs-Firmware von Logitech)?',
      fallback_wifi_ssid: 'Name des Ersatz-WLANs (leer lassen zum Überspringen, nur Ethernet)',
      fallback_wifi_password: 'Passwort des Ersatz-WLANs (leer für ein offenes Netzwerk)',
      method_update: '{name} unter {address} über das Netzwerk aktualisieren (Harmony-NG)',
      method_install: 'Auf {name} unter {address} installieren (Original-Firmware)',
    },
    error: {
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
    },
    hint: {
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
    },
  },
};

export default de;

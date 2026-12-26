import type { InstallerCatalog } from './en';

const fr: InstallerCatalog = {
  start: {
    repair: 'Un Hub qui ne démarre plus',
    repair_hint:
      'Un Hub avec la récupération USB (U-Boot-NG) : réécrire son système, par USB ou, pour un Hub Pro 2400, par le réseau.',
    title: 'Que voulez-vous installer ?',
    intro:
      'Harmony-NG remplace le logiciel du Logitech Harmony Hub et de ses télécommandes à écran. Les fichiers d’origine sont sauvegardés et vérifiés avant l’installation de Harmony-NG.',
    need_link: 'Un câble USB de données, ou le Hub sur le même réseau que cet ordinateur',
    need_wifi: 'Le nom et le mot de passe du réseau Wi-Fi que le Hub doit rejoindre',
    need_power: 'Le Hub branché pendant toute l’installation',
    python: 'Python {version} sur cet ordinateur',
    script: 'Installateur : {path}',
    script_missing:
      'install_hub.py est introuvable à côté de cette app. Choisissez-le dans le dossier tools de la version de Harmony-NG.',
    choose_script: 'Choisir install_hub.py',
    picked:
      'Ce fichier s’exécute comme un programme sur cet ordinateur : ne le choisissez que dans une version de Harmony-NG.',
    python_missing:
      'Python 3.13 ou plus récent est nécessaire et n’a pas été trouvé. Installez-le depuis python.org, puis rouvrez cette app.',
    python_too_old:
      'Python {version} est trop ancien. Installez Python 3.13 ou plus récent depuis python.org, puis rouvrez cette app.',
    begin: 'Commencer',
    fresh: 'Hub d’occasion : commencer sans appareils ni activités',
    fresh_hint:
      'Laisse hors de Harmony-NG la configuration Logitech de l’ancien propriétaire. À choisir avant la première installation : impossible de revenir en arrière depuis cette application.',
    uboot_ng: 'Installer aussi la récupération USB (U-Boot-NG)',
    uboot_ng_hint:
      'Ajoute un chargeur d’amorçage qui permet de réparer par USB un Hub qui ne démarre plus, sans câble série. Harmony Hub uniquement, pas le Pro 2400. Facultatif : le Hub fonctionne de la même façon sans lui. Avec lui, maintenir Pair à la mise sous tension lance la récupération USB au lieu de la réinitialisation d’usine.',
    stopped: 'L’installation a été arrêtée.',
    network: 'Hubs sur votre réseau',
    searching: 'Recherche des Hubs sur votre réseau…',
    none_found: 'Aucun Hub n’a répondu sur votre réseau.',
    search_again: 'Chercher à nouveau',
    address: 'Le Hub n’est pas dans la liste ? Son adresse IP',
    address_hint: 'Pour un Hub sur un autre réseau ou VLAN, que la recherche n’atteint pas.',
    address_use: 'Utiliser cette adresse',
    address_invalid: 'Saisissez une adresse IP comme 192.168.1.20, ou un nom d’hôte.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Firmware d’origine · {address}',
    hub_stock_version: 'Firmware d’origine {version} · {address}',
    update: 'Mettre à jour par le réseau',
    update_hub: 'Mettre à jour {name} par le réseau',
    install: 'Installer',
    install_hub: 'Installer Harmony-NG sur {name}',
    usb: 'Un Hub en USB',
    remote: 'Une télécommande',
    remote_hint:
      'Une Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home ou Touch, aussi pour un Hub installé avant',
  },
  steps: {
    label: 'Étapes de l’installation',
    detect: 'Trouver le Hub',
    wifi: 'Wi-Fi',
    root: 'Ouvrir le Hub',
    backup: 'Sauvegarder le firmware d’origine',
    deploy: 'Installer Harmony-NG',
    kernel6: 'Système Linux 6.18',
    verify: 'Vérifier le Hub',
  },
  steps_remote: {
    detect: 'Trouver la télécommande',
    root: 'Ouvrir la télécommande',
    backup: 'Sauvegarder les fichiers d’origine',
    kernel6: 'Système Linux 6.18',
    deploy: 'Installer l’interface de la télécommande',
    verify: 'Vérifier la télécommande',
    network: 'Réseau USB',
  },
  status: {
    waiting: 'En attente',
    running: 'En cours',
    percent: '{percent} %',
    done: 'Terminé',
    skipped: 'Ignoré',
    failed: 'Échec',
  },
  progress: {
    amount: '{done} sur {total}',
    stalled: 'aucune donnée depuis {time}',
    left: 'environ {time} restantes',
    left_soon: 'moins d’une minute restante',
    waited: '{elapsed} sur {limit} au plus',
  },
  run: {
    title_recovery: 'Réparation du Hub',
    title: 'Installation de Harmony-NG',
    writing: 'Le Hub est en cours d’écriture : laissez-le branché.',
    stopping:
      'Arrêt en cours. L’étape en cours dispose d’une minute au plus pour faire le ménage ; l’écriture du système Linux 6.18 n’est jamais interrompue.',
    stopping_quit:
      'Arrêt en cours, puis l’application se ferme. L’étape en cours dispose d’une minute au plus pour faire le ménage ; l’écriture du système Linux 6.18 n’est jamais interrompue.',
    stopping_kill:
      'Arrêt en cours. Sous Windows, l’étape en cours est arrêtée tout de suite, sans faire le ménage ; l’écriture du système Linux 6.18 n’est jamais interrompue.',
    stopping_quit_kill:
      'Arrêt en cours, puis l’application se ferme. Sous Windows, l’étape en cours est arrêtée tout de suite, sans faire le ménage ; l’écriture du système Linux 6.18 n’est jamais interrompue.',
    writing_remote: 'La télécommande est en cours d’écriture : laissez-la sur son câble USB.',
    uncut:
      'Le système Linux 6.18 est en cours d’écriture : laissez le Hub branché. Cette partie n’est jamais interrompue.',
    uncut_remote:
      'Le système Linux 6.18 est en cours d’écriture : laissez la télécommande sur son câble USB. Cette partie n’est jamais interrompue.',
    stopping_uncut:
      'Arrêt dès que le système Linux 6.18 est écrit : laissez l’appareil branché d’ici là.',
    slow_link:
      'La liaison USB est lente ({rate} Ko/s) : une sauvegarde peut prendre une heure. Branchez le câble sur un port de l’ordinateur lui-même, pas sur un hub, un dock ou un écran, ou essayez un autre câble de données.',
  },
  prompt: {
    submit: 'Continuer',
    yes: 'Oui',
    no: 'Non',
    choose: 'Choisissez une option.',
  },
  stop: {
    title: 'Arrêter l’installation ?',
    message:
      'Le Hub est en cours d’écriture. Arrêter maintenant peut le laisser à moitié installé : recommencez pour terminer. La sauvegarde du firmware d’origine est conservée.',
    message_kill:
      'Le Hub est en cours d’écriture. Sous Windows, arrêter met fin tout de suite à l’étape en cours, sans faire le ménage : le Hub peut rester à moitié installé, sans Harmony-NG en marche, jusqu’à ce que vous recommenciez. L’écriture du système Linux 6.18 n’est jamais interrompue. La sauvegarde du firmware d’origine est conservée.',
    confirm: 'Arrêter',
    keep: 'Continuer l’installation',
    message_remote:
      'La télécommande est en cours d’écriture. Arrêter maintenant peut la laisser à moitié installée : recommencez pour terminer. La sauvegarde de ses fichiers d’origine est conservée.',
    message_kill_remote:
      'La télécommande est en cours d’écriture. Sous Windows, arrêter termine l’étape en cours immédiatement, sans nettoyage : la télécommande peut rester à moitié installée jusqu’à ce que vous recommenciez. L’écriture du système Linux 6.18 n’est jamais interrompue. La sauvegarde de ses fichiers d’origine est conservée.',
    message_uncut:
      'Le système Linux 6.18 est en cours d’écriture. Interrompue, cette écriture pourrait empêcher le Hub de démarrer : l’installation ne s’arrête donc qu’à la fin de cette partie, d’ici quelques minutes. Laissez le Hub branché jusque-là.',
    message_uncut_remote:
      'Le système Linux 6.18 est en cours d’écriture. Interrompue, cette écriture pourrait empêcher la télécommande de démarrer : l’installation ne s’arrête donc qu’à la fin de cette partie, d’ici quelques minutes. Laissez la télécommande sur son câble USB jusque-là.',
    confirm_uncut: 'Arrêter après cette partie',
  },
  done: {
    recovery_title: 'Le Hub est réparé',
    recovery_hint:
      'Le Hub fonctionne avec le système Linux 6.18 de cette version, avec ses réglages. Un Hub dont l’installation ou le retour arrière a été interrompu doit relancer cet outil. Son interface web peut mettre une minute à répondre.',
    recovery_remote_title: 'La télécommande est réparée',
    recovery_remote_hint:
      'La télécommande fonctionne de nouveau avec Harmony-NG, avec ses réglages.',
    title: 'Harmony-NG est installé',
    address: 'Adresse du Hub',
    open_web_ui: 'Ouvrir l’interface web',
    backup: 'Sauvegarde du firmware d’origine',
    backup_hint: 'Gardez-la : elle remet le firmware d’origine sur le Hub.',
    remote_hint:
      'Harmony-NG fonctionne aussi sur les télécommandes Harmony à écran : installez-en une maintenant, ou plus tard depuis l’écran d’accueil.',
    remote_title: 'Télécommande prête',
    remote_backup: 'Sauvegarde des fichiers d’origine de la télécommande',
    remote_backup_hint: 'Gardez-la : elle remet les fichiers d’origine sur la télécommande.',
    another: 'Une autre télécommande',
    another_hint:
      'Une autre télécommande : débranchez celle-ci, branchez la suivante, puis installez-la.',
    remote_ui: 'Interface de la télécommande (remote_ui)',
    paired: 'Appairée avec le Hub',
    unpaired: 'Pas encore appairée avec un Hub',
    unpaired_hint:
      'Sur la télécommande, ouvrez Settings > System > RF Pairing & Link > Start Pairing to Hub, puis cliquez sur Appairer dans l’application web du Hub (Réglages > Télécommandes) dans les 30 secondes.',
    finish: 'Terminer',
    no_rollback:
      'La sauvegarde a été passée : sans elle, aucun retour au firmware de Logitech n’est possible sur ce Hub.',
    no_rollback_remote:
      'Une sauvegarde a été passée : sans elle, aucun retour au firmware d’origine de cette télécommande n’est possible.',
  },
  remote: {
    open: 'Installer une télécommande',
    title: 'Branchez la télécommande',
    intro:
      'Pour les Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home et Touch. Une fois la télécommande branchée, l’installation enchaîne ses étapes dans cette fenêtre.',
    before: 'Avant de commencer',
    unplug_hub: 'Débranchez le câble USB du Hub de cet ordinateur',
    plug_remote:
      'Branchez la télécommande avec un câble USB de données, sur son port du bas (pas la base de charge)',
    steps: 'Étapes',
    root_hint:
      'Une télécommande au firmware d’origine, une fois : donne l’accès à cet ordinateur et sauvegarde ses fichiers d’origine.',
    kernel6_hint:
      'Le système sur lequel tourne l’interface Harmony-NG : 10 à 40 minutes la première fois, avec la sauvegarde ; mis à jour à chaque nouvelle version.',
    deploy_hint: 'L’interface de la télécommande, mise à jour à chaque nouvelle version.',
    next_remote:
      'Une autre télécommande : débranchez celle-ci, branchez la suivante et recommencez. À chaque nouvelle version de Harmony-NG, réinstallez chaque télécommande : les étapes déjà faites sont sautées.',
    no_answer:
      'Une télécommande installée avec une version plus ancienne peut ne pas répondre une fois rebranchée : redémarrez-la avec le câble USB branché, puis recommencez.',
    guide: 'Guide des télécommandes',
    start: 'Installer sur cette télécommande',
    stopped: 'L’installation de la télécommande a été arrêtée.',
    plug_direct:
      'Sur un port de l’ordinateur lui-même : un hub, un dock ou un écran peut beaucoup ralentir la sauvegarde',
  },
  recovery: {
    open: 'Réparer',
    title: 'Réparer un Hub en récupération USB',
    intro:
      'Pour un Hub avec la récupération USB (U-Boot-NG) qui ne démarre plus. Le système Linux 6.18 de cette version est réécrit ; ses réglages, appareils et activités sont conservés.',
    before: 'Avant de commencer',
    enter:
      'Débranchez le Hub. Maintenez Pair enfoncé pendant que vous le branchez à cet ordinateur avec un câble USB de données, jusqu’à ce que son voyant devienne orange.',
    auto: 'Un Hub qui redémarre sans cesse de lui-même passe seul en récupération USB après sept essais : son voyant est orange. Un Hub figé ou débranché ne le fait pas : utilisez Pair.',
    pro: 'Un Hub Pro 2400 se répare par le réseau : reliez-le à ce réseau en Ethernet.',
    remote:
      'Une télécommande à écran avec récupération USB se répare par USB : branchez-la à cet ordinateur et maintenez OK et Muet pendant son démarrage, jusqu’à ce que son écran affiche la bande fastboot. Une télécommande dont le système ne démarre pas l’affiche d’elle-même.',
    steps: 'Étapes',
    kernel6_hint: 'Le noyau et le système de fichiers racine de cette version.',
    verify_hint: 'Le Hub redémarre son système.',
    start: 'Réparer ce Hub',
    stopped: 'La réparation a été arrêtée.',
  },
  failed: {
    title: 'L’installation s’est arrêtée',
    step: 'À l’étape {step}',
    retry_hint: 'Réessayer relance l’installation.',
    invalid_line: 'L’installateur a envoyé une ligne que cette app ne sait pas lire.',
    unsupported_version:
      'Cet installateur est plus récent que cette app. Utilisez l’app de la même version de Harmony-NG.',
    no_result: 'L’installateur s’est arrêté sans dire comment l’installation s’est terminée.',
  },
  backup: {
    skip: 'Passer la sauvegarde',
    skip_hint_hub:
      'Seulement pour un Hub dont le firmware d’origine est déjà sauvegardé. L’installeur demande confirmation avant de continuer sans sauvegarde.',
    skip_hint_remote:
      'L’installeur garde déjà la sauvegarde complète du système de cette télécommande s’il en trouve une sur cet ordinateur. Sinon, il demande confirmation avant de continuer.',
  },
  diagnose: {
    help: 'Quelque chose ne marche pas ?',
    hint: 'Vérifier l’accès au Hub et à la télécommande, sans rien installer',
    open: 'Diagnostic',
    title: 'Diagnostic',
    intro:
      'Vérifie cet ordinateur, ainsi que le Hub et la télécommande qu’il atteint. Rien n’y est installé ni modifié.',
    computer: 'Cet ordinateur',
    hub: 'Hub',
    remote: 'Télécommande',
    status_ok: 'OK',
    status_warn: 'À vérifier',
    status_fail: 'Problème',
    running: 'Vérification en cours… Une minute peut être nécessaire si la liaison est lente.',
    again: 'Vérifier à nouveau',
    export: 'Exporter le rapport',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Rapport enregistré dans {path}',
    report_hint:
      'Le rapport contient ces résultats et le journal de débogage, avec celui de la dernière installation. Il ne contient aucun mot de passe, mais nomme vos Hubs et leurs adresses réseau : relisez-le avant de le joindre à un ticket public.',
  },
  hub: {
    address: 'Adresse du Hub pour la prochaine exécution : {address}',
    resume: 'Si le Hub répond à cette adresse, les étapes déjà faites sont ignorées.',
    forget: 'Oublier cette adresse',
  },
  log: {
    title: 'Journal de débogage',
    filter: 'Afficher',
    filter_debug: 'Débogage',
    filter_info: 'Infos',
    filter_warn: 'Avertissements',
    filter_error: 'Erreurs',
    level_debug: 'Débogage',
    level_info: 'Info',
    level_warn: 'Avertissement',
    level_error: 'Erreur',
    copy: 'Copier',
    copied: 'Lignes copiées',
    copy_failed: 'Les lignes n’ont pas pu être copiées.',
    export: 'Exporter le journal',
    file: 'harmony-ng-installation.log',
    saved: 'Journal enregistré dans {path}',
    save_failed: 'Le journal n’a pas pu être enregistré : {error}',
    empty: 'Aucune ligne pour l’instant.',
    shown: 'Entrées affichées : {shown} sur {total}',
  },
  errors: {
    python_missing: 'Python 3.13 ou plus récent est introuvable.',
    python_too_old:
      'Python {version} est trop ancien : l’installateur demande 3.13 ou plus récent.',
    script_missing: '{path} est introuvable.',
    busy: 'Une installation est déjà en cours.',
    spawn: 'L’installateur n’a pas pu démarrer : {detail}',
    unknown: 'Un problème est survenu : {detail}',
  },
  script: {
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'Le client OpenSSH est introuvable ({missing})',
      ssh_key: 'Clé SSH {name}',
      no_ssh_key:
        'Aucune clé SSH Harmony-NG sur cet ordinateur : la première installation en crée une',
      hub_no_usb: 'Aucun Hub en USB',
      hub_usb: 'Hub en USB',
      hub_usb_ng: 'Hub en USB, avec Harmony-NG',
      hubs: 'Sur le réseau : {names}',
      no_hubs: 'Aucun Hub n’a répondu sur le réseau',
      remote_no_usb: 'Aucune télécommande en USB',
      remote_hid: 'Télécommande en USB, firmware d’origine {version}',
      remote_driver: 'Télécommande en USB, mais cet ordinateur n’a pas le pilote de son réseau USB',
      remote_usb: 'Télécommande en USB, sur son réseau USB',
      remote_address:
        'L’adaptateur réseau USB n’a que l’adresse {ip}, qui n’atteint pas la télécommande',
      address: 'Adaptateur réseau USB à l’adresse {ip}',
      ssh_silent:
        '{ip} ne répond pas en SSH (firmware d’origine pas encore ouvert, ou redémarrage en cours)',
      ssh_key_changed:
        'La clé d’hôte SSH de {ip} a changé depuis la dernière fois que cet ordinateur l’a vue',
      ssh_timeout:
        'La connexion SSH à {ip} n’a pas eu de réponse à temps : l’appareil est peut-être occupé ou en train de redémarrer. Relancez la vérification dans une minute',
      ssh_refused: 'root ne se connecte pas en SSH à {ip} avec la clé de cet ordinateur',
      ssh: 'root se connecte en SSH à {ip}',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} Mo libres dans {folder}',
      no_api: 'Les services de Harmony-NG ne répondent pas sur le Hub',
      channel_update: 'Canal de mise à jour {channel} : {version} est disponible',
      channel: 'Canal de mise à jour {channel} : à jour',
      plugins_stale: 'Plugins conçus pour une autre plateforme, qui ne démarrent pas : {names}',
      plugins: 'Plugins adaptés à ce système : {count}',
      no_speed: 'Le test de vitesse n’a pas eu de réponse',
      speed_slow:
        'Liaison USB lente : {up} Ko/s à l’envoi, {down} Ko/s à la réception. Branchez le câble sur un port de l’ordinateur lui-même (pas un hub, un dock ou un écran), ou essayez un autre câble de données',
      speed: 'Liaison : {up} Ko/s à l’envoi, {down} Ko/s à la réception',
    },
    detect: {
      recovery_searching: 'Recherche d’un Hub en récupération USB, par USB et sur le réseau',
      recovery_usb: 'Hub en récupération USB trouvé par USB ({version})',
      recovery_udp: 'Hub Pro 2400 en récupération trouvé à {address} ({version})',
      recovery_remote: 'Télécommande en récupération USB trouvée sur USB ({version})',
      looking: 'Recherche du Hub',
      ssh_system: 'Le Hub à {ip} répond en SSH (système Linux 6.18)',
      ssh_ng3: 'Le Hub à {ip} répond en SSH (noyau d’origine, Harmony-NG 3.x)',
      ssh_rooted: 'Le Hub à {ip} répond en SSH (firmware d’origine, déjà ouvert)',
      lan: 'Hub sur le réseau à {ip} (pas encore ouvert)',
      usb: 'Hub en USB',
      usb_ng: 'Hub en USB avec Harmony-NG ; root ne se connecte pas encore en SSH à {ip}',
      searching: 'Recherche des Hubs sur le réseau',
      remote_looking: 'Recherche de la télécommande sur USB',
      remote_ssh_stock: 'La télécommande répond en SSH (noyau d’origine, déjà ouverte)',
      remote_ssh_system: 'La télécommande répond en SSH (système Linux 6.18)',
      remote_hid: '{model} sur USB, firmware d’origine {version}',
      remote_http: 'Télécommande sur son réseau USB, au firmware d’origine (pas encore ouverte)',
      remote_network: 'Télécommande sur USB ; son réseau USB ne répond pas encore',
    },
    network: {
      remote_after_root: 'Le réseau USB de la télécommande arrive une fois celle-ci ouverte',
      remote_up: 'La télécommande répond à {ip}',
      remote_waiting: 'Attente du réseau USB de la télécommande',
      remote_driver: 'Windows a besoin du pilote réseau USB de la télécommande',
      remote_address:
        'Attribution d’une adresse à l’adaptateur réseau USB de la télécommande (Windows demande les droits d’administrateur)',
    },
    wifi: {
      rooted: 'Le Hub est déjà ouvert',
      on_network: 'Le Hub est déjà sur le réseau',
      harmony_ng: 'Harmony-NG fonctionne déjà sur le Hub',
      settings: 'Réglages Wi-Fi',
      kept: 'Le Hub garde son Wi-Fi (l’étape suivante vérifie qu’il est connecté)',
      set: 'L’étape suivante envoie les réglages de « {ssid} » par USB',
    },
    root: {
      ssh_works: 'L’accès root en SSH fonctionne déjà',
      rooting: 'Ouverture du Hub (accès SSH, sauvegarde du firmware d’origine)',
      usb_key: 'Installation de votre clé SSH par USB',
      done: 'L’accès root en SSH fonctionne à {ip}',
      remote_rooting:
        'Ouverture de la télécommande (accès SSH, sauvegarde de ses fichiers d’origine)',
    },
    backup: {
      ng3: 'Le Hub n’a plus le firmware d’origine : Harmony-NG est installé',
      system: 'Le Hub n’a plus le firmware d’origine : il tourne sous le système Linux 6.18',
      earlier: 'Prise auparavant : {path}',
      saving: 'Sauvegarde de /cache et /data',
      saved: 'Enregistrée et vérifiée : {path}',
      remote_system: 'La télécommande tourne déjà sous le système Linux 6.18',
      remote_saving: 'Sauvegarde de /data, /opt/luadraws et /etc de la télécommande',
      skipped_none:
        'Ignorée : aucune sauvegarde sur cet ordinateur ne permet de revenir en arrière',
    },
    kernel6: {
      recovery_writing: 'Écriture du système Linux 6.18 de cette version',
      recovery_kernel: 'Écriture du noyau',
      recovery_root: 'Écriture du système de fichiers racine',
      recovery_linux: 'Écriture du noyau de la télécommande',
      recovery_remote_done: 'Le noyau de la télécommande est écrit',
      recovery_done: 'Le noyau et le système de fichiers racine sont écrits',
      kept: 'Le Hub garde son système Linux 6.18',
      moved: 'Le Hub exécute le système Linux 6.18 (déplacé de {old} vers {new})',
      switching: 'Passage au système Linux 6.18',
      updating: 'Mise à jour du système Linux 6.18',
      unchanged: 'Le Hub a déjà ce noyau et ce système de fichiers racine',
      done: 'Le Hub tourne sous le système Linux 6.18',
      uboot_ng: 'Le Hub tourne sous le système Linux 6.18, avec la récupération USB (U-Boot-NG)',
      uboot_ng_refused:
        'Le Hub fonctionne avec le système Linux 6.18 ; la récupération USB (U-Boot-NG) n’a pas été installée, rien n’a été écrit',
      remote_kept: 'La télécommande garde son système Linux 6.18',
      remote_preparing: 'Installation de ce dont le passage a besoin sur le noyau d’origine',
      remote_done: 'La télécommande tourne sous le système Linux 6.18',
      remote_unchanged: 'La télécommande a déjà ce noyau et ce système de fichiers racine',
    },
    deploy: {
      deploying: 'Installation de Harmony-NG',
      done: 'Harmony-NG installé',
    },
    verify: {
      recovery_starting: 'Démarrage du Hub',
      recovery_done: 'Le Hub a démarré son système',
      recovery_remote_starting: 'Démarrage de la télécommande',
      recovery_remote_done: 'La télécommande a démarré son système',
      checking: 'Vérification des services et de l’interface web',
      moved: 'Le Hub est passé de {old} à {new} après le déploiement',
      done: 'Les services tournent et l’interface web répond',
      plugins: 'Mise à jour des plugins pour ce système : {count}',
      done_plugins:
        'Les services tournent et l’interface web répond. Mettez à jour ces plugins dans Paramètres, Plugins : {names}',
      done_plugins_unchecked:
        'Les services tournent et l’interface web répond. Les plugins n’ont pas pu être vérifiés : regardez dans Paramètres, Plugins.',
      remote_checking: 'Vérification que l’interface de la télécommande tourne',
      remote_paired:
        'L’interface de la télécommande {version} tourne ; la télécommande est appairée avec un Hub',
      remote_unpaired:
        'L’interface de la télécommande {version} tourne ; la télécommande n’est pas encore appairée avec un Hub',
    },
    prompt: {
      host_key:
        'La clé d’hôte SSH de {ip} a changé (Hub rouvert, réinitialisé ou remplacé ?). Oublier l’ancienne clé et faire confiance à la nouvelle ?',
      hub_ip: 'L’adresse IP du Hub sur votre réseau',
      method: 'Comment le Hub est-il connecté ?',
      method_usb: 'Câble USB (Harmony Hub)',
      method_lan: 'Réseau seulement (Harmony Pro 2400, ou un Hub que l’USB ne voit pas)',
      wifi_setup:
        'Régler le Wi-Fi du Hub maintenant ? (Non : il est déjà sur votre réseau 2,4 GHz)',
      wifi_ssid: 'Nom du réseau Wi-Fi (2,4 GHz)',
      wifi_ssid_empty: 'Le nom du réseau ne peut pas être vide. Nom du réseau Wi-Fi (2,4 GHz)',
      wifi_password: 'Mot de passe Wi-Fi de « {ssid} »',
      root_wifi_ssid: 'Nom du réseau Wi-Fi (2,4 GHz)',
      root_wifi_password: 'Mot de passe Wi-Fi de « {ssid} »',
      battery:
        'Le Hub est-il alimenté par une source sur batterie (batterie externe, ordinateur portable) ? Une coupure de courant pendant l’écriture du noyau peut le rendre inutilisable.',
      battery_stock:
        'Le Hub est-il alimenté par une source sur batterie (batterie externe, ordinateur portable) ? Une coupure de courant pendant l’écriture du noyau peut le rendre inutilisable. Tout le contenu de /cache est effacé (le système Linux 6.18 en crée un nouveau ; l’installation remet ensuite les fichiers de Harmony-NG).',
      battery_old_layout:
        'Le Hub est-il alimenté par une source sur batterie (batterie externe, ordinateur portable) ? Une coupure de courant pendant l’écriture du noyau peut le rendre inutilisable. Tout le contenu de /cache sauf les indicateurs de démarrage est effacé (l’installation remet ensuite les fichiers de Harmony-NG).',
      firmware_update:
        'Le firmware n’est pas le plus récent. Télécharger et installer d’abord le dernier firmware officiel ({version}) ?',
      icons:
        '{file} est introuvable. Le créer maintenant (environ 1 350 icônes d’appareils et d’activités, depuis une sauvegarde de télécommande sur cet ordinateur s’il y en a une, sinon depuis le firmware de télécommande de Logitech) ?',
      fallback_wifi_ssid:
        'Nom du réseau Wi-Fi de secours (laisser vide pour passer, Ethernet seulement)',
      fallback_wifi_password: 'Mot de passe Wi-Fi de secours (vide pour un réseau ouvert)',
      method_update: 'Mettre à jour {name} à {address} par le réseau (Harmony-NG)',
      method_install: 'Installer sur {name} à {address} (firmware d’origine)',
      remote_driver:
        'Installer maintenant le pilote réseau USB de la télécommande ? Windows demande les droits d’administrateur.',
      remote_switch:
        'La télécommande redémarre sur le système Linux 6.18. Gardez-la chargée et sur son câble USB jusqu’à son retour (10 à 40 minutes avec sa sauvegarde). Continuer ?',
    },
    error: {
      recovery_not_found: 'Aucun Hub en récupération USB n’a été trouvé en {limit} s.',
      recovery_several: '{count} Hubs en récupération USB ont été trouvés.',
      recovery_images: 'Le système Linux 6.18 de cette version est inutilisable : {detail}',
      recovery_usb_access: 'Le Hub en récupération USB ne peut pas être ouvert : {detail}',
      recovery_not_hub:
        'L’appareil en mode fastboot n’est pas un Hub en récupération USB ({version}) : rien n’a été écrit.',
      recovery_device: 'Le Hub en récupération USB ne répond plus : {detail}',
      recovery_write: 'L’écriture de {part} a échoué : {detail}',
      recovery_no_start: 'Le Hub n’a pas démarré son système en {limit} s.',
      recovery_remote_no_start: 'La télécommande n’a pas démarré son système en {limit} s.',
      host_key_changed: 'La clé d’hôte SSH de {ip} a changé.',
      unknown_kernel: '{ip} tourne sous le noyau {release} : ce n’est pas un Harmony Hub.',
      no_address: 'Aucune adresse de Hub n’a été donnée.',
      root_failed:
        'L’ouverture du Hub s’est arrêtée (code de sortie {status}) ; voir le journal de débogage.',
      no_ssh: 'Le Hub a été ouvert, mais root ne se connecte pas en SSH à {ip}.',
      no_ssh_usb_key:
        'La clé SSH a été installée par USB, mais root ne se connecte pas en SSH à {ip}.',
      usb_network:
        'Le Hub en USB fait tourner Harmony-NG, mais SSH ne répond ni sur son réseau USB ({ip}) ni en Wi-Fi.',
      ssh_key: 'Aucune clé SSH à installer par USB : {error}',
      usb_key_failed:
        'Le Hub n’a accepté aucune clé SSH par USB (code de sortie {status}) ; voir le journal de débogage.',
      backup_failed:
        'Aucune sauvegarde vérifiée du firmware d’origine : plus rien n’est écrit sur le Hub.',
      kernel6_required:
        'Ce Harmony-NG a besoin du système Linux 6.18 ; le Hub tourne sous le noyau d’origine.',
      kernel6_failed:
        'L’écriture du système Linux 6.18 s’est arrêtée (code de sortie {status}) ; voir le journal de débogage.',
      deploy_missing: 'deploy_hub.py est introuvable à côté de l’installateur.',
      deploy_failed:
        'L’installation de Harmony-NG s’est arrêtée (code de sortie {status}) ; voir le journal de débogage.',
      verify_ssh: 'La connexion SSH à {ip} a échoué : les services n’ont pas pu être vérifiés.',
      verify_daemon: 'hub_daemon ne tourne pas sur le Hub.',
      verify_web: 'L’interface web ne répond pas sur {ip}:{port}.',
      internal: 'Erreur inattendue : {error}',
      no_ssh_client: 'Le client OpenSSH est introuvable ({missing}).',
      known_hosts: 'Le fichier known_hosts de SSH est inutilisable : {problem}',
      cancelled: 'Annulé : rien de plus n’a été fait.',
      cancelled_stop: 'Annulé : {stop}.',
      interrupted: 'Interrompu.',
      interrupted_stop: 'Interrompu : {stop}.',
      interrupted_step: 'Interrompu',
      ng_no_ssh:
        '{name} à {ip} a Harmony-NG, mais root ne se connecte pas en SSH depuis cet ordinateur.',
      remote_unknown_kernel:
        'L’appareil à l’adresse {ip} tourne sous le noyau {release} : ce n’est pas une télécommande Harmony.',
      remote_tool_missing: '{tool} est introuvable à côté de l’installateur.',
      remote_driver: 'Le réseau USB de la télécommande n’a pas de pilote sur cet ordinateur.',
      remote_no_ssh:
        'La télécommande répond en SSH, mais root ne se connecte pas avec la clé de cet ordinateur.',
      remote_address:
        'L’adaptateur réseau USB de la télécommande n’a pas d’adresse sur le réseau de la télécommande.',
      remote_ssh_silent: 'La télécommande est là à {ip}, mais son SSH ne répond pas.',
      remote_no_answer:
        'Le réseau USB de la télécommande est là, mais la télécommande ne répond pas à {ip}.',
      remote_usb_access: '{details}',
      remote_none: 'Aucune télécommande trouvée sur USB.',
      remote_root_failed:
        'L’ouverture de la télécommande s’est arrêtée (code de sortie {status}) ; voir le journal de débogage.',
      remote_no_ssh_after_root:
        'La télécommande a été ouverte, mais root ne se connecte pas en SSH à {ip}.',
      remote_backup_failed:
        'Pas de sauvegarde vérifiée de la télécommande : plus rien n’y est écrit.',
      remote_kernel6_required:
        'Ce Harmony-NG a besoin du système Linux 6.18 ; la télécommande tourne sous le noyau d’origine.',
      remote_deploy_failed:
        'L’installation de Harmony-NG sur la télécommande s’est arrêtée (code de sortie {status}) ; voir le journal de débogage.',
      remote_kernel6_failed:
        'L’écriture du système Linux 6.18 sur la télécommande s’est arrêtée (code de sortie {status}) ; voir le journal de débogage.',
      remote_verify_ssh:
        'La connexion SSH à la télécommande a échoué : son interface n’a pas pu être vérifiée.',
      remote_verify_ui: 'L’interface de la télécommande (remote_ui) ne tourne pas.',
      remote_verify_version: 'L’interface de la télécommande n’est pas celle de cette version.',
      remote_hub_on_usb: 'Un Harmony Hub est sur USB, pas une télécommande.',
    },
    hint: {
      recovery_not_found:
        'Maintenez Pair enfoncé en branchant le Hub, jusqu’à ce que son voyant devienne orange, puis recommencez. Un Hub Pro 2400 doit être sur ce réseau en Ethernet.',
      recovery_several: 'Ne branchez que le Hub à réparer, puis recommencez.',
      recovery_images: 'Utilisez l’installeur d’une version complète de Harmony-NG.',
      recovery_usb_access:
        'Sous Linux, installez la règle udev de la version (tools/udev/60-harmony.rules), rebranchez le Hub, puis recommencez.',
      recovery_not_hub:
        'Débranchez les autres appareils en mode fastboot, comme un téléphone, puis recommencez.',
      recovery_device:
        'Laissez le Hub branché : il reste en récupération USB jusqu’à ce qu’un système soit écrit. Recommencez ; si son voyant est éteint, maintenez Pair en le branchant.',
      recovery_write:
        'Laissez le Hub branché et recommencez : il reste en récupération USB jusqu’à ce qu’un système soit écrit.',
      recovery_no_start:
        'Si son voyant est orange, il est de nouveau en récupération USB : recommencez, et envoyez le journal exporté si cela se reproduit.',
      recovery_remote_no_start:
        'Si elle affiche le logo avec la bande fastboot, elle est de nouveau en récupération USB : recommencez, et envoyez le journal exporté si cela se reproduit.',
      host_key_changed:
        'Vérifiez que {ip} est bien votre Hub, puis relancez l’installation et acceptez la nouvelle clé.',
      check_address: 'Vérifiez l’adresse du Hub.',
      enter_address: 'Saisissez l’adresse du Hub.',
      root_failed:
        'Corrigez la cause indiquée dans le journal de débogage, puis relancez l’installation.',
      no_ssh: 'Vérifiez que {ip} est bien l’adresse du Hub, puis relancez l’installation.',
      usb_network:
        'Débranchez le câble USB, rebranchez-le et attendez une minute : cet ordinateur doit créer une carte réseau pour le Hub (adresse 192.168.7.2). Relancez ensuite l’installation.',
      ssh_key: 'Corrigez la clé indiquée, puis relancez l’installation.',
      usb_key_failed:
        'Si le journal de débogage indique que le Hub a déjà une clé, ou si le Hub est sous Harmony-NG 3.x (qui n’accepte aucune clé par USB), copiez la clé avec laquelle le Hub a été ouvert (les fichiers harmony_owner_ du dossier .ssh de l’ordinateur qui l’a ouvert) dans le dossier .ssh de cet ordinateur, puis relancez l’installation.',
      backup_failed:
        'Corrigez la cause indiquée dans le journal de débogage, puis relancez l’installation.',
      kernel6_required: 'Relancez l’installation avec le système Linux 6.18.',
      deploy_missing: 'Utilisez l’installateur d’une version complète.',
      verify_ssh: 'Attendez que le Hub revienne, puis ouvrez l’interface web dans un navigateur.',
      verify_daemon: 'Consultez /tmp/harmony-init.log sur le Hub.',
      verify_web:
        'Attendez une minute et ouvrez-la dans un navigateur ; consultez /tmp/harmony-init.log sur le Hub.',
      kernel_write:
        'Lisez les dernières lignes du journal de débogage : si elles disent que l’écriture du noyau a échoué, ne redémarrez pas le Hub et relancez l’installation tout de suite.',
      resume: 'Relancez l’installation : elle vérifie le Hub et saute les étapes déjà faites.',
      run_again: 'Relancez l’installation.',
      no_ssh_client:
        'Installez le client OpenSSH (Windows : Paramètres > Fonctionnalités facultatives > Client OpenSSH), puis relancez l’installation.',
      known_hosts: 'Corrigez le propriétaire du fichier indiqué.',
      ng_no_ssh:
        'Lancez l’installation sur l’ordinateur qui a installé Harmony-NG sur ce Hub : il a la clé SSH du Hub. Si le Hub vient de redémarrer, attendez une minute et réessayez.',
      remote_kernel_write:
        'Lisez les dernières lignes du journal de débogage : si elles disent que l’écriture du noyau a échoué, ne redémarrez pas la télécommande et relancez l’installation tout de suite.',
      remote_resume:
        'Relancez l’installation : elle vérifie la télécommande et saute les étapes déjà faites.',
      remote_driver:
        'Installez le pilote (Windows demande les droits d’administrateur), puis relancez l’installation.',
      remote_driver_manual:
        'Windows n’a pas pu installer seul le pilote du réseau USB de la télécommande. Dans le Gestionnaire de périphériques, faites un clic droit sur la télécommande (un périphérique série USB ou port COM, ou un périphérique avec un signe d’avertissement), puis Mettre à jour le pilote > Parcourir mon poste de travail pour rechercher des pilotes > Choisir parmi une liste de pilotes disponibles sur mon ordinateur > Cartes réseau > Microsoft > Remote NDIS Compatible Device, et confirmez. Si la liste n’a pas Cartes réseau, utilisez Disque fourni et ouvrez C:\\Windows\\INF\\netrndis.inf. Relancez ensuite l’installation.',
      remote_no_ssh:
        'Lancez l’installation sur l’ordinateur qui a ouvert cette télécommande : il a sa clé SSH.',
      remote_address_windows:
        'Relancez l’installation et autorisez la modification quand Windows demande les droits d’administrateur : seul cet adaptateur reçoit une adresse.',
      remote_address_command:
        'Donnez-lui-en une dans un terminal, puis relancez l’installation : {command}',
      remote_ssh_silent:
        'Redémarrez la télécommande avec le câble USB branché, puis relancez l’installation : avec le noyau d’origine, le SSH par USB ne démarre que si la télécommande démarre avec le câble branché.',
      remote_no_answer:
        'Redémarrez la télécommande avec le câble USB branché (une télécommande installée avec une version plus ancienne peut ne donner aucune adresse à cet ordinateur jusque-là), puis relancez l’installation.',
      remote_no_answer_windows:
        'Redémarrez la télécommande avec le câble USB branché (une télécommande installée avec une version plus ancienne peut ne donner aucune adresse à cet ordinateur jusque-là), puis relancez l’installation. Si elle ne répond toujours pas, réinstallez le pilote réseau USB de la télécommande (tools/setup_remote_driver.ps1, en administrateur) : il donne une adresse à l’adaptateur.',
      remote_usb_access:
        'Donnez à cet ordinateur l’accès à la télécommande (sous Linux, la règle udev du guide de la télécommande), puis relancez l’installation.',
      remote_plug:
        'Branchez la télécommande avec un câble USB de données sur son port du bas (pas la base de charge), allumez-la, puis relancez l’installation.',
      remote_restart:
        'Redémarrez la télécommande avec le câble USB branché, puis relancez l’installation.',
      remote_hub_on_usb:
        'Débranchez le câble USB du Hub, branchez la télécommande avec un câble USB de données sur son port du bas, puis relancez l’installation.',
    },
    stop: {
      killed: '{tool} a été arrêté net au milieu de son étape',
      killed_restarted:
        '{tool} a été arrêté net au milieu de son étape ; les services du Hub ont été redémarrés',
      killed_not_restarted:
        '{tool} a été arrêté net au milieu de son étape ; les services du Hub n’ont pas pu être redémarrés : lancez /data/harmony/init.sh start sur {ip}',
      ended: '{tool} a été arrêté au milieu de son étape et l’a terminée',
      timeout:
        '{tool} n’a pas terminé son étape en {seconds} s et a été arrêté net : le Hub peut être à moitié installé',
      killed_half:
        '{tool} a été arrêté net au milieu de son étape : le Hub peut être à moitié installé',
      remote_timeout:
        '{tool} n’a pas terminé son étape en {seconds} s et a été arrêté : la télécommande peut être à moitié installée',
      remote_killed_half:
        '{tool} a été arrêté au milieu de son étape : la télécommande peut être à moitié installée',
      uncut: 'Ne débranchez pas : cette partie n’est jamais interrompue, un arrêt attend sa fin',
      uncut_ended: 'La partie jamais interrompue est terminée',
    },
  },
};

export default fr;

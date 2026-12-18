import type { InstallerCatalog } from './en';

const fr: InstallerCatalog = {
  start: {
    title: 'Installer Harmony-NG sur un Hub',
    intro:
      'Harmony-NG remplace le logiciel d’un Logitech Harmony Hub. Le firmware d’origine est sauvegardé et vérifié avant l’installation de Harmony-NG.',
    needs: 'Ce qu’il vous faut',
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
    stopped: 'L’installation a été arrêtée.',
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
  status: {
    waiting: 'En attente',
    running: 'En cours',
    percent: '{percent} %',
    done: 'Terminé',
    skipped: 'Ignoré',
    failed: 'Échec',
  },
  run: {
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
  },
  done: {
    title: 'Harmony-NG est installé',
    address: 'Adresse du Hub',
    open_web_ui: 'Ouvrir l’interface web',
    backup: 'Sauvegarde du firmware d’origine',
    backup_hint: 'Gardez-la : elle remet le firmware d’origine sur le Hub.',
    remote_hint:
      'Harmony-NG fonctionne aussi sur les télécommandes Harmony à écran : installez-en une maintenant, ou plus tard depuis l’écran d’accueil.',
  },
  remote: {
    open: 'Installer une télécommande',
    title: 'Installer Harmony-NG sur une télécommande',
    intro:
      'Pour les Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home et Touch. Chaque étape s’ouvre dans une fenêtre de terminal, où elle pose ses questions et montre sa progression.',
    before: 'Avant de commencer',
    unplug_hub: 'Débranchez le câble USB du Hub de cet ordinateur',
    plug_remote:
      'Branchez la télécommande avec un câble USB de données, sur son port du bas (pas la base de charge)',
    steps: 'Étapes',
    root: 'Ouvrir la télécommande',
    root_hint:
      'Une fois par télécommande : donne l’accès à cet ordinateur et sauvegarde ses fichiers d’origine.',
    kernel6: 'Système Linux 6.18',
    kernel6_hint:
      'Une fois par télécommande, après l’avoir ouverte : environ 20 minutes avec sa sauvegarde. L’interface Harmony-NG fonctionne dessus.',
    deploy: 'Installer Harmony-NG',
    deploy_hint: 'Installe l’interface de la télécommande. Relancez-la pour la mettre à jour.',
    run: 'Lancer',
    run_step: 'Lancer : {step}',
    next_remote:
      'Une autre télécommande : débranchez celle-ci, branchez la suivante et relancez les étapes.',
    opened: '{step} tourne dans une fenêtre de terminal : répondez à ses questions là-bas.',
    manual: 'Aucune fenêtre de terminal n’a pu s’ouvrir. Lancez ces commandes dans un terminal :',
    manual_detail: 'Le terminal a répondu : {detail}',
    command: 'Commandes à lancer',
    close_terminal: 'L’étape est terminée. Appuyez sur Entrée pour fermer cette fenêtre.',
    guide: 'Guide des télécommandes',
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
};

export default fr;

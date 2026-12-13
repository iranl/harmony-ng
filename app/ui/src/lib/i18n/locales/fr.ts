import type { Catalog } from './en';

const fr: Catalog = {
  terms: {
    activity: 'Activité',
    device: 'Appareil',
    command: 'Commande',
    input: 'Entrée',
    remote: 'Télécommande',
    hub: 'Hub',
    turn_off: 'Éteindre',
    fix_it: 'Réparer',
  },
  app: {
    name: 'Harmony-NG',
    loading: 'Chargement…',
  },
  nav: {
    remote: 'Télécommande',
    activities: 'Activités',
    devices: 'Appareils',
    settings: 'Paramètres',
    primary: 'Navigation principale',
    not_found: 'Page introuvable',
    not_found_body: 'L’adresse ne correspond à aucun écran.',
    open_remote: 'Ouvrir la télécommande',
    route_error: 'Cet écran n’a pas pu être chargé.',
  },
  screen: {
    activity_editor: 'Modifier l’activité',
    device: 'Appareil',
    device_commands: 'Commandes',
    settings_section: 'Paramètres',
    remote_settings: 'Télécommande',
    gallery: 'Galerie de composants',
    placeholder: "Cet écran n'est pas encore disponible.",
  },
  actions: {
    save: 'Enregistrer',
    cancel: 'Annuler',
    close: 'Fermer',
    retry: 'Réessayer',
    delete: 'Supprimer',
    back: 'Retour',
    show_password: 'Afficher le mot de passe',
    hide_password: 'Masquer le mot de passe',
  },
  counts: {
    activities: {
      one: '{count} activité',
      other: '{count} activités',
    },
  },
  kpkg: {
    title: 'Pilotes',
    usb_storage: 'Stockage USB',
    usb_wifi: 'Adaptateur Wi-Fi USB',
    installing: 'Installation depuis la source de mise à jour…',
    installed: 'Installé',
    restart: "Installé : redémarrez le Hub pour utiliser l'adaptateur",
    needed_adapter: "Adaptateur {driver} trouvé : installez ses pilotes pour l'utiliser",
    needed_usb_data: 'Les données sont sur une clé USB : installez ses pilotes',
    missing: 'Non installé : le Hub le télécharge au besoin',
    failed: 'Dernier essai échoué : {message}',
    update_required:
      'Vient avec le système plus récent de la source de mise à jour : mettez le Hub à jour',
    install: 'Installer',
    remove: 'Supprimer',
    update: 'Mettre le Hub à jour',
    updating: 'Mise à jour lancée : le Hub redémarre à la fin',
  },
  session: {
    title: 'Connexion',
    username: 'Nom d’utilisateur',
    password: 'Mot de passe',
    submit: 'Se connecter',
    invalid: 'Nom d’utilisateur ou mot de passe incorrect.',
    locked: {
      one: 'Trop de tentatives : réessayez dans {count} seconde.',
      other: 'Trop de tentatives : réessayez dans {count} secondes.',
    },
    unreachable: 'Le Hub n’a pas répondu : vérifiez la connexion et réessayez.',
  },
  errors: {
    generic: 'Une erreur est survenue : {error}',
    hub_unreachable: 'Hub injoignable',
    hub_sign_in: 'Connexion requise sur ce Hub',
  },
};

export default fr;

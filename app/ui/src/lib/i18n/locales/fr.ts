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
  errors: {
    generic: 'Une erreur est survenue : {error}',
    hub_unreachable: 'Hub injoignable',
    hub_sign_in: 'Connexion requise sur ce Hub',
  },
};

export default fr;

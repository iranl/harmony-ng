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
  nav: {
    remote: 'Télécommande',
    activities: 'Activités',
    devices: 'Appareils',
    settings: 'Paramètres',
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
  },
};

export default fr;

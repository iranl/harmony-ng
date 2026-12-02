import type { Catalog } from './en';

const es: Catalog = {
  terms: {
    activity: 'Actividad',
    device: 'Dispositivo',
    command: 'Comando',
    input: 'Entrada',
    remote: 'Mando',
    hub: 'Hub',
    turn_off: 'Apagar',
    fix_it: 'Solucionar',
  },
  nav: {
    remote: 'Mando',
    activities: 'Actividades',
    devices: 'Dispositivos',
    settings: 'Ajustes',
  },
  actions: {
    save: 'Guardar',
    cancel: 'Cancelar',
    close: 'Cerrar',
    retry: 'Reintentar',
    delete: 'Eliminar',
    back: 'Atrás',
    show_password: 'Mostrar contraseña',
    hide_password: 'Ocultar contraseña',
  },
  counts: {
    activities: {
      one: '{count} actividad',
      other: '{count} actividades',
    },
  },
  errors: {
    generic: 'Algo ha ido mal: {error}',
  },
};

export default es;

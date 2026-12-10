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
  app: {
    name: 'Harmony-NG',
    loading: 'Cargando…',
  },
  nav: {
    remote: 'Mando',
    activities: 'Actividades',
    devices: 'Dispositivos',
    settings: 'Ajustes',
    primary: 'Navegación principal',
    not_found: 'Página no encontrada',
    not_found_body: 'La dirección no corresponde a ninguna pantalla.',
    open_remote: 'Abrir el mando',
    route_error: 'No se ha podido cargar esta pantalla.',
  },
  screen: {
    activity_editor: 'Editar actividad',
    device: 'Dispositivo',
    device_commands: 'Comandos',
    settings_section: 'Ajustes',
    remote_settings: 'Mando',
    gallery: 'Galería de componentes',
    placeholder: 'Esta pantalla aún no está disponible.',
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
    hub_unreachable: 'Hub inalcanzable',
    hub_sign_in: 'Este Hub requiere iniciar sesión',
  },
};

export default es;

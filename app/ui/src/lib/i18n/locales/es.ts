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
  kpkg: {
    title: 'Controladores',
    usb_storage: 'Almacenamiento USB',
    usb_wifi: 'Adaptador Wi-Fi USB',
    installing: 'Instalando desde la fuente de actualización…',
    installed: 'Instalado',
    restart: 'Instalado: reinicie el Hub para usar el adaptador',
    needed_adapter: 'Adaptador {driver} encontrado: instale sus controladores para usarlo',
    needed_usb_data: 'Los datos están en una memoria USB: instale sus controladores',
    missing: 'No instalado: el Hub lo descarga cuando hace falta',
    failed: 'El último intento falló: {message}',
    update_required:
      'Viene con el sistema más reciente de la fuente de actualización: actualice el Hub',
    install: 'Instalar',
    remove: 'Quitar',
    update: 'Actualizar el Hub',
    updating: 'Actualización iniciada: el Hub se reinicia al terminar',
  },
  session: {
    title: 'Iniciar sesión',
    username: 'Nombre de usuario',
    password: 'Contraseña',
    submit: 'Iniciar sesión',
    invalid: 'Nombre de usuario o contraseña incorrectos.',
    locked: {
      one: 'Demasiados intentos: vuelve a intentarlo en {count} segundo.',
      other: 'Demasiados intentos: vuelve a intentarlo en {count} segundos.',
    },
    unreachable: 'El Hub no respondió: comprueba la conexión y vuelve a intentarlo.',
  },
  errors: {
    generic: 'Algo ha ido mal: {error}',
    hub_unreachable: 'Hub inalcanzable',
    hub_sign_in: 'Este Hub requiere iniciar sesión',
  },
};

export default es;

import type { InstallerCatalog } from './en';

const es: InstallerCatalog = {
  start: {
    title: 'Instalar Harmony-NG en un Hub',
    intro:
      'Harmony-NG sustituye el software de un Logitech Harmony Hub. El firmware original se guarda y se comprueba antes de instalar Harmony-NG.',
    needs: 'Qué necesita',
    need_link: 'Un cable USB de datos, o el Hub en la misma red que este ordenador',
    need_wifi: 'El nombre y la contraseña de la red Wi-Fi a la que se unirá el Hub',
    need_power: 'El Hub enchufado durante toda la instalación',
    python: 'Python {version} en este ordenador',
    script: 'Instalador: {path}',
    script_missing:
      'No se encontró install_hub.py junto a esta app. Elíjalo en la carpeta tools de la versión de Harmony-NG.',
    choose_script: 'Elegir install_hub.py',
    picked:
      'Este archivo se ejecuta como un programa en este ordenador: elíjalo solo de una versión de Harmony-NG.',
    python_missing:
      'Se necesita Python 3.13 o posterior y no se encontró. Instálelo desde python.org y vuelva a abrir esta app.',
    python_too_old:
      'Python {version} es demasiado antiguo. Instale Python 3.13 o posterior desde python.org y vuelva a abrir esta app.',
    begin: 'Empezar',
    fresh: 'Hub de segunda mano: empezar sin dispositivos ni actividades',
    fresh_hint:
      'Deja fuera de Harmony-NG la configuración Logitech del dueño anterior. Elíjalo antes de la primera instalación: no se puede deshacer desde esta aplicación.',
    stopped: 'La instalación se detuvo.',
  },
  steps: {
    label: 'Pasos de la instalación',
    detect: 'Encontrar el Hub',
    wifi: 'Wi-Fi',
    root: 'Abrir el Hub',
    backup: 'Copia del firmware original',
    deploy: 'Instalar Harmony-NG',
    kernel6: 'Sistema Linux 6.18',
    verify: 'Comprobar el Hub',
  },
  status: {
    waiting: 'En espera',
    running: 'En curso',
    percent: '{percent} %',
    done: 'Hecho',
    skipped: 'Omitido',
    failed: 'Error',
  },
  run: {
    title: 'Instalando Harmony-NG',
    writing: 'Se está escribiendo en el Hub: déjelo enchufado.',
    stopping:
      'Deteniendo. El paso en curso tiene hasta un minuto para terminar de limpiar; la escritura del sistema Linux 6.18 nunca se interrumpe.',
    stopping_quit:
      'Deteniendo; después la aplicación se cierra. El paso en curso tiene hasta un minuto para terminar de limpiar; la escritura del sistema Linux 6.18 nunca se interrumpe.',
    stopping_kill:
      'Deteniendo. En Windows, el paso en curso se termina de inmediato, sin limpiar; la escritura del sistema Linux 6.18 nunca se interrumpe.',
    stopping_quit_kill:
      'Deteniendo; después la aplicación se cierra. En Windows, el paso en curso se termina de inmediato, sin limpiar; la escritura del sistema Linux 6.18 nunca se interrumpe.',
  },
  prompt: {
    submit: 'Continuar',
    yes: 'Sí',
    no: 'No',
    choose: 'Elija una opción.',
  },
  stop: {
    title: '¿Detener la instalación?',
    message:
      'Se está escribiendo en el Hub. Detenerla ahora puede dejarlo a medio instalar: empiece de nuevo para terminar. La copia del firmware original se conserva.',
    message_kill:
      'Se está escribiendo en el Hub. En Windows, detener termina el paso en curso de inmediato, sin limpiar: el Hub puede quedar a medio instalar, sin Harmony-NG en marcha, hasta que vuelva a empezar. La escritura del sistema Linux 6.18 nunca se interrumpe. La copia de seguridad del firmware original se conserva.',
    confirm: 'Detener',
    keep: 'Seguir instalando',
  },
  done: {
    title: 'Harmony-NG está instalado',
    address: 'Dirección del Hub',
    open_web_ui: 'Abrir la interfaz web',
    backup: 'Copia del firmware original',
    backup_hint: 'Consérvela: sirve para volver a poner el firmware original en el Hub.',
    remote_hint:
      'Harmony-NG también funciona en los mandos Harmony con pantalla: instala uno ahora, o más tarde desde la pantalla de inicio.',
  },
  remote: {
    open: 'Instalar un mando',
    title: 'Instalar Harmony-NG en un mando',
    intro:
      'Para Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home y Touch. Cada paso se abre en una ventana de terminal, donde hace sus preguntas y muestra su progreso.',
    before: 'Antes de empezar',
    unplug_hub: 'Desconecta el cable USB del Hub de este ordenador',
    plug_remote:
      'Conecta el mando con un cable USB de datos, en su puerto inferior (no en la base de carga)',
    steps: 'Pasos',
    root: 'Abrir el mando',
    root_hint: 'Una vez por mando: da acceso a este ordenador y guarda sus archivos originales.',
    kernel6: 'Sistema Linux 6.18',
    kernel6_hint:
      'Una vez por mando, después de abrirlo: unos 20 minutos con su copia de seguridad. La interfaz de Harmony-NG funciona sobre él.',
    deploy: 'Instalar Harmony-NG',
    deploy_hint: 'Instala la interfaz del mando. Vuelve a ejecutarlo para actualizarla.',
    run: 'Ejecutar',
    run_step: 'Ejecutar: {step}',
    next_remote: 'Otro mando: desconecta este, conecta el siguiente y vuelve a ejecutar los pasos.',
    opened: '{step} se ejecuta en una ventana de terminal: responde allí a sus preguntas.',
    manual: 'No se pudo abrir ninguna ventana de terminal. Ejecuta estos comandos en un terminal:',
    manual_detail: 'El terminal respondió: {detail}',
    command: 'Comandos que ejecutar',
    close_terminal: 'El paso ha terminado. Pulsa Intro para cerrar esta ventana.',
    guide: 'Guía de los mandos',
  },
  failed: {
    title: 'La instalación se detuvo',
    step: 'En el paso {step}',
    retry_hint: 'Reintentar vuelve a ejecutar la instalación.',
    invalid_line: 'El instalador envió una línea que esta app no puede leer.',
    unsupported_version:
      'Este instalador es más reciente que esta app. Use la app de la misma versión de Harmony-NG.',
    no_result: 'El instalador se detuvo sin decir cómo terminó la instalación.',
  },
  hub: {
    address: 'Dirección del Hub para la próxima ejecución: {address}',
    resume: 'Si el Hub responde en esta dirección, se omiten los pasos que ya tiene.',
    forget: 'Olvidar esta dirección',
  },
  log: {
    title: 'Registro de depuración',
    filter: 'Mostrar',
    filter_debug: 'Depuración',
    filter_info: 'Información',
    filter_warn: 'Avisos',
    filter_error: 'Errores',
    level_debug: 'Depuración',
    level_info: 'Info',
    level_warn: 'Aviso',
    level_error: 'Error',
    copy: 'Copiar',
    copied: 'Líneas copiadas',
    copy_failed: 'No se pudieron copiar las líneas.',
    export: 'Exportar el registro',
    file: 'harmony-ng-instalacion.log',
    saved: 'Registro guardado en {path}',
    save_failed: 'No se pudo guardar el registro: {error}',
    empty: 'Todavía no hay líneas.',
    shown: 'Entradas mostradas: {shown} de {total}',
  },
  errors: {
    python_missing: 'No se encontró Python 3.13 o posterior.',
    python_too_old:
      'Python {version} es demasiado antiguo: el instalador necesita 3.13 o posterior.',
    script_missing: 'No se encontró {path}.',
    busy: 'Ya hay una instalación en curso.',
    spawn: 'El instalador no pudo empezar: {detail}',
    unknown: 'Algo salió mal: {detail}',
  },
};

export default es;

import type { InstallerCatalog } from './en';

const es: InstallerCatalog = {
  start: {
    repair: 'Un Hub que ya no arranca',
    repair_hint:
      'Un Hub con recuperación por USB (U-Boot-NG): volver a escribir su sistema, por USB o, en un Hub Pro 2400, por la red.',
    title: '¿Qué quiere instalar?',
    intro:
      'Harmony-NG sustituye el software del Logitech Harmony Hub y de sus mandos con pantalla. Los archivos originales se guardan y se comprueban antes de instalar Harmony-NG.',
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
    uboot_ng: 'Instalar también la recuperación por USB (U-Boot-NG)',
    uboot_ng_hint:
      'Añade un cargador de arranque que permite reparar por USB un Hub que ya no arranca, sin cable serie. Solo Harmony Hub, no el Pro 2400. Opcional: el Hub funciona igual sin él. Con él, mantener pulsado Pair al encender inicia la recuperación por USB en lugar del restablecimiento de fábrica.',
    stopped: 'La instalación se detuvo.',
    network: 'Hubs en su red',
    searching: 'Buscando Hubs en su red…',
    none_found: 'Ningún Hub respondió en su red.',
    search_again: 'Buscar de nuevo',
    address: '¿El Hub no está en la lista? Su dirección IP',
    address_hint: 'Para un Hub en otra red o VLAN, que la búsqueda no alcanza.',
    address_use: 'Usar esta dirección',
    address_invalid: 'Introduzca una dirección IP como 192.168.1.20, o un nombre de host.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Firmware original · {address}',
    hub_stock_version: 'Firmware original {version} · {address}',
    update: 'Actualizar por la red',
    update_hub: 'Actualizar {name} por la red',
    install: 'Instalar',
    install_hub: 'Instalar Harmony-NG en {name}',
    usb: 'Un Hub por USB',
    remote: 'Un mando',
    remote_hint:
      'Un Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home o Touch, también para un Hub instalado antes',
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
  steps_remote: {
    detect: 'Buscar el mando',
    root: 'Abrir el mando',
    backup: 'Copia de los archivos originales',
    kernel6: 'Sistema Linux 6.18',
    deploy: 'Instalar la interfaz del mando',
    verify: 'Comprobar el mando',
    network: 'Red USB',
  },
  status: {
    waiting: 'En espera',
    running: 'En curso',
    percent: '{percent} %',
    done: 'Hecho',
    skipped: 'Omitido',
    failed: 'Error',
  },
  progress: {
    amount: '{done} de {total}',
    stalled: 'sin datos desde hace {time}',
    left: 'quedan unos {time}',
    left_soon: 'queda menos de un minuto',
    waited: '{elapsed} de {limit} como máximo',
  },
  run: {
    title_recovery: 'Reparando el Hub',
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
    writing_remote: 'Se está escribiendo en el mando: déjelo conectado al cable USB.',
    uncut:
      'Se está escribiendo el sistema Linux 6.18: mantén el Hub enchufado. Esta parte nunca se interrumpe.',
    uncut_remote:
      'Se está escribiendo el sistema Linux 6.18: mantén el mando en su cable USB. Esta parte nunca se interrumpe.',
    stopping_uncut:
      'Se detendrá en cuanto el sistema Linux 6.18 esté escrito: mantén el dispositivo enchufado hasta entonces.',
    slow_link:
      'La conexión USB es lenta ({rate} KB/s): una copia puede tardar una hora. Conecte el cable a un puerto del propio ordenador, no a un concentrador, una base o un monitor, o pruebe otro cable de datos.',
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
    message_remote:
      'Se está escribiendo en el mando. Detenerlo ahora puede dejarlo a medio instalar: vuelva a empezar para terminar. La copia de sus archivos originales se conserva.',
    message_kill_remote:
      'Se está escribiendo en el mando. En Windows, detenerlo termina el paso en curso de inmediato, sin limpiar: el mando puede quedar a medio instalar hasta que vuelva a empezar. La escritura del sistema Linux 6.18 nunca se interrumpe. La copia de sus archivos originales se conserva.',
    message_uncut:
      'Se está escribiendo el sistema Linux 6.18. Si se interrumpe, el Hub podría no arrancar, así que la instalación solo se detiene al terminar esta parte, en unos minutos. Mantén el Hub enchufado hasta entonces.',
    message_uncut_remote:
      'Se está escribiendo el sistema Linux 6.18. Si se interrumpe, el mando podría no arrancar, así que la instalación solo se detiene al terminar esta parte, en unos minutos. Mantén el mando en su cable USB hasta entonces.',
    confirm_uncut: 'Detener tras esta parte',
  },
  done: {
    recovery_title: 'El Hub está reparado',
    recovery_hint:
      'El Hub funciona con el sistema Linux 6.18 de esta versión, con sus ajustes. Un Hub cuya instalación o vuelta atrás se interrumpió necesita que esa herramienta se ejecute de nuevo. Su interfaz web puede tardar un minuto en responder.',
    recovery_remote_title: 'El mando está reparado',
    recovery_remote_hint: 'El mando vuelve a funcionar con Harmony-NG, con sus ajustes.',
    title: 'Harmony-NG está instalado',
    address: 'Dirección del Hub',
    open_web_ui: 'Abrir la interfaz web',
    backup: 'Copia del firmware original',
    backup_hint: 'Consérvela: sirve para volver a poner el firmware original en el Hub.',
    remote_hint:
      'Harmony-NG también funciona en los mandos Harmony con pantalla: instala uno ahora, o más tarde desde la pantalla de inicio.',
    remote_title: 'Mando listo',
    remote_backup: 'Copia de los archivos originales del mando',
    remote_backup_hint:
      'Consérvela: sirve para volver a poner los archivos originales en el mando.',
    another: 'Otro mando',
    another_hint: 'Otro mando: desconecte este, conecte el siguiente y luego instálelo.',
    remote_ui: 'Interfaz del mando (remote_ui)',
    paired: 'Emparejado con el Hub',
    unpaired: 'Aún sin emparejar con un Hub',
    unpaired_hint:
      'En el mando, abra Settings > System > RF Pairing & Link > Start Pairing to Hub y luego pulse Emparejar en la aplicación web del Hub (Ajustes > Mandos) en 30 segundos.',
    finish: 'Terminar',
    no_rollback:
      'Se omitió la copia de seguridad: sin ella no se puede volver al firmware de Logitech en este Hub.',
    no_rollback_remote:
      'Se omitió una copia de seguridad: sin ella no se puede volver al firmware original de este mando.',
  },
  remote: {
    open: 'Instalar un mando',
    title: 'Conecte el mando',
    intro:
      'Para los Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home y Touch. Una vez conectado, la instalación ejecuta sus pasos uno tras otro en esta ventana.',
    before: 'Antes de empezar',
    unplug_hub: 'Desconecta el cable USB del Hub de este ordenador',
    plug_remote:
      'Conecta el mando con un cable USB de datos, en su puerto inferior (no en la base de carga)',
    steps: 'Pasos',
    root_hint:
      'Un mando con su firmware original, una vez: da acceso a este ordenador y guarda sus archivos originales.',
    kernel6_hint:
      'El sistema en el que funciona la interfaz de Harmony-NG: de 10 a 40 minutos la primera vez, con la copia de seguridad; se actualiza con cada nueva versión.',
    deploy_hint: 'La interfaz del mando, actualizada con cada nueva versión.',
    next_remote:
      'Otro mando: desconecte este, conecte el siguiente y vuelva a empezar. Con cada nueva versión de Harmony-NG, vuelva a instalar cada mando: se omiten los pasos que ya tiene.',
    no_answer:
      'Un mando configurado con una versión anterior puede no responder al volver a conectarlo: reinícielo con el cable USB conectado y vuelva a empezar.',
    guide: 'Guía de los mandos',
    start: 'Instalar en este mando',
    stopped: 'La instalación del mando se detuvo.',
    plug_direct:
      'En un puerto del propio ordenador: un concentrador, una base o un monitor pueden hacer muy lenta la copia',
  },
  recovery: {
    open: 'Reparar',
    title: 'Reparar un Hub en recuperación por USB',
    intro:
      'Para un Hub con recuperación por USB (U-Boot-NG) que ya no arranca. Se vuelve a escribir el sistema Linux 6.18 de esta versión; se conservan sus ajustes, dispositivos y actividades.',
    before: 'Antes de empezar',
    enter:
      'Desconecte el Hub. Mantenga pulsado Pair mientras lo conecta a este ordenador con un cable USB de datos, hasta que su luz se ponga ámbar.',
    auto: 'Un Hub que se reinicia solo una y otra vez entra en recuperación por USB por sí mismo tras siete intentos: su luz es ámbar. Un Hub que se cuelga o se desenchufó no lo hace: use Pair.',
    pro: 'Un Hub Pro 2400 se repara por la red: conéctelo a esta red por Ethernet.',
    remote:
      'Un mando con pantalla con recuperación por USB se repara por USB: conéctelo a este ordenador y mantenga pulsados OK y Silencio mientras arranca, hasta que su pantalla muestre la banda de fastboot. Un mando cuyo sistema no arranca la muestra por sí solo.',
    steps: 'Pasos',
    kernel6_hint: 'El kernel y el sistema de archivos raíz de esta versión.',
    verify_hint: 'El Hub vuelve a arrancar su sistema.',
    start: 'Reparar este Hub',
    stopped: 'La reparación se detuvo.',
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
  backup: {
    skip: 'Omitir la copia de seguridad',
    skip_hint_hub:
      'Solo para un Hub cuyo firmware original ya haya guardado. El instalador pregunta antes de seguir sin copia de seguridad.',
    skip_hint_remote:
      'Si en este ordenador ya hay una copia completa del sistema de este mando, el instalador la conserva. Si no la hay, pregunta antes de seguir.',
  },
  diagnose: {
    help: '¿Algo no funciona?',
    hint: 'Comprobar la conexión con el Hub y el mando, sin instalar nada',
    open: 'Diagnóstico',
    title: 'Diagnóstico',
    intro:
      'Comprueba este ordenador, y el Hub y el mando a los que llega. En ellos no se instala ni se cambia nada.',
    computer: 'Este ordenador',
    hub: 'Hub',
    remote: 'Mando',
    status_ok: 'Correcto',
    status_warn: 'Revisar',
    status_fail: 'Problema',
    running: 'Comprobando… Con una conexión lenta puede tardar un minuto.',
    again: 'Comprobar de nuevo',
    export: 'Exportar informe',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Informe guardado en {path}',
    report_hint:
      'El informe contiene estos resultados y el registro de depuración, también el de la última instalación. No lleva ninguna contraseña, pero nombra sus Hubs y sus direcciones de red: léalo antes de adjuntarlo a una incidencia pública.',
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
  script: {
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'No se encontró el cliente OpenSSH ({missing})',
      ssh_key: 'Clave SSH {name}',
      no_ssh_key:
        'No hay clave SSH de Harmony-NG en este ordenador: la primera instalación crea una',
      hub_no_usb: 'Ningún Hub por USB',
      hub_usb: 'Hub por USB',
      hub_usb_ng: 'Hub por USB, con Harmony-NG',
      hubs: 'En la red: {names}',
      no_hubs: 'Ningún Hub ha respondido en la red',
      remote_no_usb: 'Ningún mando por USB',
      remote_hid: 'Mando por USB, firmware original {version}',
      remote_driver: 'Mando por USB, pero este ordenador no tiene el controlador de su red USB',
      remote_usb: 'Mando por USB, en su red USB',
      remote_address: 'El adaptador de red USB solo tiene la dirección {ip}, que no llega al mando',
      address: 'Adaptador de red USB en {ip}',
      ssh_silent: '{ip} no responde por SSH (firmware original aún sin abrir, o reiniciándose)',
      ssh_key_changed:
        'La clave de host SSH de {ip} ha cambiado desde la última vez que este ordenador la vio',
      ssh_timeout:
        'El inicio de sesión SSH en {ip} no respondió a tiempo: puede que el dispositivo esté ocupado o reiniciándose. Vuelve a comprobarlo en un minuto',
      ssh_refused: 'root no inicia sesión por SSH en {ip} con la clave de este ordenador',
      ssh: 'root inicia sesión por SSH en {ip}',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} MB libres en {folder}',
      no_api: 'Los servicios de Harmony-NG no responden en el Hub',
      channel_update: 'Canal de actualización {channel}: {version} está disponible',
      channel: 'Canal de actualización {channel}: al día',
      plugins_stale: 'Complementos hechos para otra plataforma, que no arrancan: {names}',
      plugins: 'Complementos adecuados para este sistema: {count}',
      no_speed: 'La prueba de velocidad no obtuvo respuesta',
      speed_slow:
        'Conexión USB lenta: {up} KB/s de subida, {down} KB/s de bajada. Conecte el cable a un puerto del propio ordenador (no a un concentrador, una base o un monitor) o pruebe otro cable de datos',
      speed: 'Conexión: {up} KB/s de subida, {down} KB/s de bajada',
    },
    detect: {
      recovery_searching: 'Buscando un Hub en recuperación por USB, por USB y en la red',
      recovery_usb: 'Se encontró un Hub en recuperación por USB ({version})',
      recovery_udp: 'Se encontró un Hub Pro 2400 en recuperación en {address} ({version})',
      recovery_remote: 'Se encontró un mando en recuperación por USB ({version})',
      looking: 'Buscando el Hub',
      ssh_system: 'El Hub en {ip} responde por SSH (sistema Linux 6.18)',
      ssh_ng3: 'El Hub en {ip} responde por SSH (kernel original, Harmony-NG 3.x)',
      ssh_rooted: 'El Hub en {ip} responde por SSH (firmware original, ya abierto)',
      lan: 'Hub en la red en {ip} (aún no abierto)',
      usb: 'Hub por USB',
      usb_ng: 'Hub por USB con Harmony-NG; root aún no inicia sesión por SSH en {ip}',
      searching: 'Buscando Hubs en la red',
      remote_looking: 'Buscando el mando por USB',
      remote_ssh_stock: 'El mando responde por SSH (kernel original, ya abierto)',
      remote_ssh_system: 'El mando responde por SSH (sistema Linux 6.18)',
      remote_hid: '{model} por USB, firmware original {version}',
      remote_http: 'Mando en su red USB con el firmware original (aún sin abrir)',
      remote_network: 'Mando por USB; su red USB aún no responde',
    },
    network: {
      remote_after_root: 'La red USB del mando aparece una vez abierto',
      remote_up: 'El mando responde en {ip}',
      remote_waiting: 'Esperando la red USB del mando',
      remote_driver: 'Windows necesita el controlador de red USB del mando',
      remote_address:
        'Asignando una dirección al adaptador de red USB del mando (Windows pide derechos de administrador)',
    },
    wifi: {
      rooted: 'El Hub ya está abierto',
      on_network: 'El Hub ya está en la red',
      harmony_ng: 'Harmony-NG ya funciona en el Hub',
      settings: 'Ajustes de Wi-Fi',
      kept: 'El Hub conserva su Wi-Fi (el siguiente paso comprueba que está conectado)',
      set: 'El siguiente paso envía los ajustes de «{ssid}» por USB',
    },
    root: {
      ssh_works: 'El acceso root por SSH ya funciona',
      rooting: 'Abriendo el Hub (acceso SSH, copia del firmware original)',
      usb_key: 'Instalando su clave SSH por USB',
      done: 'El acceso root por SSH funciona en {ip}',
      remote_rooting: 'Abriendo el mando (acceso SSH, copia de sus archivos originales)',
    },
    backup: {
      ng3: 'El Hub ya no tiene el firmware original: Harmony-NG está instalado',
      system: 'El Hub ya no tiene el firmware original: funciona con el sistema Linux 6.18',
      earlier: 'Hecha antes: {path}',
      saving: 'Copiando /cache y /data',
      saved: 'Guardada y comprobada: {path}',
      remote_system: 'El mando ya funciona con el sistema Linux 6.18',
      remote_saving: 'Copiando /data, /opt/luadraws y /etc del mando',
      skipped_none: 'Omitida: no hay en este ordenador ninguna copia para volver atrás',
    },
    kernel6: {
      recovery_writing: 'Escribiendo el sistema Linux 6.18 de esta versión',
      recovery_kernel: 'Escribiendo el kernel',
      recovery_root: 'Escribiendo el sistema de archivos raíz',
      recovery_linux: 'Escribiendo el kernel del mando',
      recovery_remote_done: 'El kernel del mando está escrito',
      recovery_done: 'El kernel y el sistema de archivos raíz están escritos',
      kept: 'El Hub conserva su sistema Linux 6.18',
      moved: 'El Hub ejecuta el sistema Linux 6.18 (cambiado de {old} a {new})',
      switching: 'Cambiando al sistema Linux 6.18',
      updating: 'Actualizando el sistema Linux 6.18',
      unchanged: 'El Hub ya tiene este kernel y este sistema de archivos raíz',
      done: 'El Hub funciona con el sistema Linux 6.18',
      uboot_ng: 'El Hub funciona con el sistema Linux 6.18, con recuperación por USB (U-Boot-NG)',
      uboot_ng_refused:
        'El Hub funciona con el sistema Linux 6.18; la recuperación por USB (U-Boot-NG) no se instaló, no se escribió nada',
      remote_kept: 'El mando conserva su sistema Linux 6.18',
      remote_preparing: 'Instalando lo que el cambio necesita en el kernel original',
      remote_done: 'El mando funciona con el sistema Linux 6.18',
      remote_unchanged: 'El mando ya tiene este núcleo y este sistema de archivos raíz',
    },
    deploy: {
      deploying: 'Instalando Harmony-NG',
      done: 'Harmony-NG instalado',
    },
    verify: {
      recovery_starting: 'Arrancando el Hub',
      recovery_done: 'El Hub arrancó su sistema',
      recovery_remote_starting: 'Iniciando el mando',
      recovery_remote_done: 'El mando inició su sistema',
      checking: 'Comprobando los servicios y la interfaz web',
      moved: 'El Hub pasó de {old} a {new} tras la instalación',
      done: 'Los servicios funcionan y la interfaz web responde',
      plugins: 'Actualizando plugins para este sistema: {count}',
      done_plugins:
        'Los servicios funcionan y la interfaz web responde. Actualice estos plugins en Ajustes, Plugins: {names}',
      done_plugins_unchecked:
        'Los servicios funcionan y la interfaz web responde. No se pudieron comprobar los plugins: mire en Ajustes, Plugins.',
      remote_checking: 'Comprobando que la interfaz del mando funciona',
      remote_paired:
        'La interfaz del mando {version} funciona; el mando está emparejado con un Hub',
      remote_unpaired:
        'La interfaz del mando {version} funciona; el mando aún no está emparejado con un Hub',
    },
    prompt: {
      host_key:
        'La clave de host SSH de {ip} ha cambiado (¿Hub abierto de nuevo, restablecido o sustituido?). ¿Olvidar la clave antigua y confiar en la nueva?',
      hub_ip: 'La dirección IP del Hub en su red',
      method: '¿Cómo está conectado el Hub?',
      method_usb: 'Cable USB (Harmony Hub)',
      method_lan: 'Solo red (Harmony Pro 2400, o un Hub que el USB no ve)',
      wifi_setup: '¿Configurar ahora el Wi-Fi del Hub? (No: ya está en su red de 2,4 GHz)',
      wifi_ssid: 'Nombre de la red Wi-Fi (2,4 GHz)',
      wifi_ssid_empty: 'El nombre de la red no puede estar vacío. Nombre de la red Wi-Fi (2,4 GHz)',
      wifi_password: 'Contraseña Wi-Fi de «{ssid}»',
      root_wifi_ssid: 'Nombre de la red Wi-Fi (2,4 GHz)',
      root_wifi_password: 'Contraseña Wi-Fi de «{ssid}»',
      battery:
        '¿Está el Hub alimentado por una fuente con batería (batería externa, portátil)? Un corte de corriente mientras se escribe el kernel puede inutilizarlo.',
      battery_stock:
        '¿Está el Hub alimentado por una fuente con batería (batería externa, portátil)? Un corte de corriente mientras se escribe el kernel puede inutilizarlo. Se borra todo /cache (el sistema Linux 6.18 crea uno nuevo; después la instalación vuelve a poner los archivos de Harmony-NG).',
      battery_old_layout:
        '¿Está el Hub alimentado por una fuente con batería (batería externa, portátil)? Un corte de corriente mientras se escribe el kernel puede inutilizarlo. Se borra todo /cache salvo los indicadores de arranque (después la instalación vuelve a poner los archivos de Harmony-NG).',
      firmware_update:
        'El firmware no es el más reciente. ¿Descargar e instalar primero el firmware oficial más reciente ({version})?',
      icons:
        'No se encontró {file}. ¿Crearlo ahora (unos 1350 iconos de dispositivos y actividades, a partir de una copia de un mando en este ordenador si la hay, si no del firmware de mando de Logitech)?',
      fallback_wifi_ssid:
        'Nombre de la red Wi-Fi de reserva (déjelo vacío para omitirla, solo Ethernet)',
      fallback_wifi_password: 'Contraseña de la red Wi-Fi de reserva (vacía para una red abierta)',
      method_update: 'Actualizar {name} en {address} por la red (Harmony-NG)',
      method_install: 'Instalar en {name} en {address} (firmware original)',
      remote_driver:
        '¿Instalar ahora el controlador de red USB del mando? Windows pide derechos de administrador.',
      remote_switch:
        'El mando se reinicia con el sistema Linux 6.18. Manténgalo cargado y conectado al cable USB hasta que vuelva (de 10 a 40 minutos con su copia de seguridad). ¿Continuar?',
    },
    error: {
      recovery_not_found: 'No se encontró ningún Hub en recuperación por USB en {limit} s.',
      recovery_several: 'Se encontraron {count} Hubs en recuperación por USB.',
      recovery_images: 'El sistema Linux 6.18 de esta versión no se puede usar: {detail}',
      recovery_usb_access: 'No se puede abrir el Hub en recuperación por USB: {detail}',
      recovery_not_hub:
        'El dispositivo en modo fastboot no es un Hub en recuperación por USB ({version}): no se escribió nada.',
      recovery_device: 'El Hub en recuperación por USB dejó de responder: {detail}',
      recovery_write: 'Falló la escritura de {part}: {detail}',
      recovery_no_start: 'El Hub no arrancó su sistema en {limit} s.',
      recovery_remote_no_start: 'El mando no inició su sistema en {limit} s.',
      host_key_changed: 'La clave de host SSH de {ip} ha cambiado.',
      unknown_kernel: '{ip} funciona con el kernel {release}: no es un Harmony Hub.',
      no_address: 'No se indicó ninguna dirección del Hub.',
      root_failed:
        'La apertura del Hub se detuvo (código de salida {status}); consulte el registro de depuración.',
      no_ssh: 'El Hub se abrió, pero root no inicia sesión por SSH en {ip}.',
      no_ssh_usb_key:
        'La clave SSH se instaló por USB, pero root no inicia sesión por SSH en {ip}.',
      usb_network:
        'El Hub por USB ejecuta Harmony-NG, pero SSH no responde ni en su red USB ({ip}) ni por Wi-Fi.',
      ssh_key: 'No hay ninguna clave SSH que instalar por USB: {error}',
      usb_key_failed:
        'El Hub no aceptó ninguna clave SSH por USB (código de salida {status}); consulte el registro de depuración.',
      backup_failed:
        'No hay copia comprobada del firmware original: no se escribe nada más en el Hub.',
      kernel6_required:
        'Este Harmony-NG necesita el sistema Linux 6.18; el Hub funciona con el kernel original.',
      kernel6_failed:
        'La escritura del sistema Linux 6.18 se detuvo (código de salida {status}); consulte el registro de depuración.',
      deploy_missing: 'No se encontró deploy_hub.py junto al instalador.',
      deploy_failed:
        'La instalación de Harmony-NG se detuvo (código de salida {status}); consulte el registro de depuración.',
      verify_ssh: 'Falló la conexión SSH a {ip}: no se pudieron comprobar los servicios.',
      verify_daemon: 'hub_daemon no está en marcha en el Hub.',
      verify_web: 'La interfaz web no responde en {ip}:{port}.',
      internal: 'Error inesperado: {error}',
      no_ssh_client: 'No se encontró el cliente OpenSSH ({missing}).',
      known_hosts: 'No se puede usar el archivo known_hosts de SSH: {problem}',
      cancelled: 'Cancelado: no se hizo nada más.',
      cancelled_stop: 'Cancelado: {stop}.',
      interrupted: 'Interrumpido.',
      interrupted_stop: 'Interrumpido: {stop}.',
      interrupted_step: 'Interrumpido',
      ng_no_ssh:
        '{name} en {ip} tiene Harmony-NG, pero root no inicia sesión por SSH desde este ordenador.',
      remote_unknown_kernel:
        'El dispositivo en {ip} usa el kernel {release}: no es un mando Harmony.',
      remote_tool_missing: 'No se encontró {tool} junto al instalador.',
      remote_driver: 'La red USB del mando no tiene controlador en este ordenador.',
      remote_no_ssh:
        'El mando responde por SSH, pero root no inicia sesión con la clave de este ordenador.',
      remote_address: 'El adaptador de red USB del mando no tiene dirección en la red del mando.',
      remote_ssh_silent: 'El mando está en {ip}, pero su SSH no responde.',
      remote_no_answer: 'La red USB del mando está, pero el mando no responde en {ip}.',
      remote_usb_access: '{details}',
      remote_none: 'No se encontró ningún mando por USB.',
      remote_root_failed:
        'La apertura del mando se detuvo (código de salida {status}); vea el registro de depuración.',
      remote_no_ssh_after_root: 'El mando se abrió, pero root no inicia sesión por SSH en {ip}.',
      remote_backup_failed: 'No hay copia comprobada del mando: no se escribe nada más en él.',
      remote_kernel6_required:
        'Este Harmony-NG necesita el sistema Linux 6.18; el mando usa el kernel original.',
      remote_deploy_failed:
        'La instalación de Harmony-NG en el mando se detuvo (código de salida {status}); vea el registro de depuración.',
      remote_kernel6_failed:
        'La escritura del sistema Linux 6.18 en el mando se detuvo (código de salida {status}); vea el registro de depuración.',
      remote_verify_ssh: 'Falló SSH al mando: no se pudo comprobar su interfaz.',
      remote_verify_ui: 'La interfaz del mando (remote_ui) no funciona.',
      remote_verify_version: 'La interfaz del mando no es la de esta versión.',
      remote_hub_on_usb: 'Hay un Harmony Hub por USB, no un mando.',
    },
    hint: {
      recovery_not_found:
        'Mantenga pulsado Pair al conectar el Hub, hasta que su luz se ponga ámbar, y vuelva a empezar. Un Hub Pro 2400 debe estar en esta red por Ethernet.',
      recovery_several: 'Conecte solo el Hub que quiere reparar y vuelva a empezar.',
      recovery_images: 'Use el instalador de una versión completa de Harmony-NG.',
      recovery_usb_access:
        'En Linux, instale la regla udev de la versión (tools/udev/60-harmony.rules), vuelva a conectar el Hub y vuelva a empezar.',
      recovery_not_hub:
        'Desconecte otros dispositivos en modo fastboot, como un teléfono, y empiece de nuevo.',
      recovery_device:
        'Mantenga el Hub conectado: sigue en recuperación por USB hasta que se escriba un sistema. Vuelva a empezar; si su luz está apagada, mantenga pulsado Pair al conectarlo.',
      recovery_write:
        'Mantenga el Hub conectado y vuelva a empezar: sigue en recuperación por USB hasta que se escriba un sistema.',
      recovery_no_start:
        'Si su luz es ámbar, vuelve a estar en recuperación por USB: vuelva a empezar y envíe el registro exportado si vuelve a ocurrir.',
      recovery_remote_no_start:
        'Si muestra el logotipo con la banda de fastboot, vuelve a estar en recuperación por USB: empiece de nuevo y envíe el registro exportado si vuelve a ocurrir.',
      host_key_changed:
        'Compruebe que {ip} es su Hub, luego vuelva a ejecutar la instalación y acepte la nueva clave.',
      check_address: 'Compruebe la dirección del Hub.',
      enter_address: 'Introduzca la dirección del Hub.',
      root_failed:
        'Corrija la causa que indica el registro de depuración y vuelva a ejecutar la instalación.',
      no_ssh: 'Compruebe que {ip} es la dirección del Hub y vuelva a ejecutar la instalación.',
      usb_network:
        'Desconecte el cable USB, vuelva a conectarlo y espere un minuto: este ordenador debe configurar un adaptador de red para el Hub (dirección 192.168.7.2). Después vuelva a ejecutar la instalación.',
      ssh_key: 'Corrija la clave indicada y vuelva a ejecutar la instalación.',
      usb_key_failed:
        'Si el registro de depuración dice que el Hub ya tiene una clave, o el Hub ejecuta Harmony-NG 3.x (que no acepta claves por USB), copie la clave con la que se abrió el Hub (los archivos harmony_owner_ de la carpeta .ssh del ordenador que lo abrió) en la carpeta .ssh de este ordenador y vuelva a ejecutar la instalación.',
      backup_failed:
        'Corrija la causa que indica el registro de depuración y vuelva a ejecutar la instalación.',
      kernel6_required: 'Vuelva a ejecutar la instalación con el sistema Linux 6.18.',
      deploy_missing: 'Use el instalador de un paquete de versión completo.',
      verify_ssh: 'Espere a que el Hub vuelva y abra la interfaz web en un navegador.',
      verify_daemon: 'Consulte /tmp/harmony-init.log en el Hub.',
      verify_web:
        'Espere un minuto y ábrala en un navegador; consulte /tmp/harmony-init.log en el Hub.',
      kernel_write:
        'Lea las últimas líneas del registro de depuración: si dicen que falló la escritura del kernel, no reinicie el Hub y vuelva a ejecutar la instalación enseguida.',
      resume: 'Vuelva a ejecutar la instalación: comprueba el Hub y omite los pasos ya hechos.',
      run_again: 'Vuelva a ejecutar la instalación.',
      no_ssh_client:
        'Instale el cliente OpenSSH (Windows: Configuración > Características opcionales > Cliente OpenSSH) y vuelva a ejecutar la instalación.',
      known_hosts: 'Corrija el propietario del archivo indicado.',
      ng_no_ssh:
        'Ejecute la instalación en el ordenador que instaló Harmony-NG en este Hub: tiene la clave SSH del Hub. Si el Hub acaba de reiniciarse, espere un minuto y vuelva a intentarlo.',
      remote_kernel_write:
        'Lea las últimas líneas del registro de depuración: si dicen que la escritura del kernel falló, no reinicie el mando y vuelva a ejecutar la instalación de inmediato.',
      remote_resume:
        'Vuelva a ejecutar la instalación: comprueba el mando y omite los pasos ya hechos.',
      remote_driver:
        'Instale el controlador (Windows pide derechos de administrador) y vuelva a ejecutar la instalación.',
      remote_driver_manual:
        'Windows no pudo instalar por sí solo el controlador de la red USB del mando. En el Administrador de dispositivos, haga clic derecho en el mando (un dispositivo serie USB o puerto COM, o un dispositivo con un signo de advertencia) y elija Actualizar controlador > Buscar controladores en mi equipo > Elegir en una lista de controladores disponibles en el equipo > Adaptadores de red > Microsoft > Remote NDIS Compatible Device, y confirme. Si la lista no tiene Adaptadores de red, use Usar disco y abra C:\\Windows\\INF\\netrndis.inf. Después vuelva a ejecutar la instalación.',
      remote_no_ssh:
        'Ejecute la instalación en el ordenador que abrió este mando: tiene su clave SSH.',
      remote_address_windows:
        'Vuelva a ejecutar la instalación y permita el cambio cuando Windows pida derechos de administrador: solo este adaptador recibe una dirección.',
      remote_address_command:
        'Asígnele una en un terminal y vuelva a ejecutar la instalación: {command}',
      remote_ssh_silent:
        'Reinicie el mando con el cable USB conectado y vuelva a ejecutar la instalación: con el kernel original, SSH por USB solo se inicia cuando el mando arranca con el cable conectado.',
      remote_no_answer:
        'Reinicie el mando con el cable USB conectado (un mando configurado con una versión anterior puede no dar dirección a este ordenador hasta entonces) y vuelva a ejecutar la instalación.',
      remote_no_answer_windows:
        'Reinicie el mando con el cable USB conectado (un mando configurado con una versión anterior puede no dar dirección a este ordenador hasta entonces) y vuelva a ejecutar la instalación. Si sigue sin responder, vuelva a instalar el controlador de red USB del mando (tools/setup_remote_driver.ps1, como administrador): da una dirección al adaptador.',
      remote_usb_access:
        'Dé a este ordenador acceso al mando (en Linux, la regla udev de la guía del mando) y vuelva a ejecutar la instalación.',
      remote_plug:
        'Conecte el mando con un cable USB de datos en su puerto inferior (no en la base de carga), enciéndalo y vuelva a ejecutar la instalación.',
      remote_restart:
        'Reinicie el mando con el cable USB conectado y vuelva a ejecutar la instalación.',
      remote_hub_on_usb:
        'Desconecte el cable USB del Hub, conecte el mando con un cable USB de datos en su puerto inferior y vuelva a ejecutar la instalación.',
    },
    stop: {
      killed: '{tool} se cortó en mitad de su paso',
      killed_restarted:
        '{tool} se cortó en mitad de su paso; los servicios del Hub se volvieron a iniciar',
      killed_not_restarted:
        '{tool} se cortó en mitad de su paso; los servicios del Hub no se pudieron volver a iniciar: ejecute /data/harmony/init.sh start en {ip}',
      ended: '{tool} se detuvo en mitad de su paso y lo terminó',
      timeout:
        '{tool} no terminó su paso en {seconds} s y se cortó: el Hub puede haber quedado a medio instalar',
      killed_half:
        '{tool} se cortó en mitad de su paso: el Hub puede haber quedado a medio instalar',
      remote_timeout:
        '{tool} no terminó su paso en {seconds} s y se cerró: el mando puede quedar a medio instalar',
      remote_killed_half:
        '{tool} se cerró a mitad de su paso: el mando puede quedar a medio instalar',
      uncut: 'No desconectes: esta parte nunca se interrumpe, una detención espera a que termine',
      uncut_ended: 'Ha terminado la parte que nunca se interrumpe',
    },
  },
};

export default es;

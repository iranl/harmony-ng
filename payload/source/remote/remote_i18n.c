#ifdef HARMONY_EXTERNAL_TEXT
#include "remote_fb.h"
#endif
#include "remote_i18n.h"
#include <string.h>

remote_lang_t g_language = REMOTE_LANG_EN;

static const char * const g_remote_strings[STR_COUNT][REMOTE_LANG_COUNT] = {
    /* STR_ACTIVITIES */
    { "ACTIVITIES", "AKTIVITAETEN", "ACTIVITES", "ACTIVITEITEN", "ACTIVIDADES", "ATTIVITA", "פעילויות" },
    /* STR_DEVICES */
    { "DEVICES", "GERAETE", "DISPOSITIFS", "APPARATEN", "DISPOSITIVOS", "DISPOSITIVI", "מכשירים" },
    /* STR_COMMANDS */
    { "COMMANDS", "BEFEHLE", "COMMANDES", "OPDRACHTEN", "COMANDOS", "COMANDI", "פקודות" },
    /* STR_SETTINGS */
    { "SETTINGS", "EINSTELLUNGEN", "PARAMETRES", "INSTELLINGEN", "AJUSTES", "IMPOSTAZIONI", "הגדרות" },
    /* STR_RF_PAIRING */
    { "RF PAIRING", "RF KOPPLUNG", "PAIRAGE RF", "RF KOPPELING", "VINCULAR RF", "ABBINA RF", "צימוד אלחוטי" },
    /* STR_NOT_PAIRED */
    { "NOT PAIRED", "NICHT GEKOPPELT", "NON PAIRE", "NIET GEKOPPELD", "NO VINCULADO", "NON ABBINATO", "לא מצומד" },
    /* STR_NO_HUB */
    { "NO HUB", "KEIN HUB", "PAS DE HUB", "GEEN HUB", "SIN HUB", "NO HUB", "אין רכזת" },
    /* STR_TAB_ACT */
    { "ACT", "AKT", "ACT", "ACT", "ACT", "ATT", "פעילות" },
    /* STR_TAB_CMD */
    { "CMD", "BEF", "CMD", "OPD", "CMD", "CMD", "פקודות" },
    /* STR_TAB_DEV */
    { "DEV", "GER", "DIS", "APP", "DIS", "DIS", "מכשיר" },

    /* STR_NO_ACTIVITIES */
    { "No Activities", "Keine Aktivitaeten", "Aucune activite", "Geen activiteiten", "Sin actividades", "Nessuna attivita", "אין פעילויות" },
    /* STR_SYNCING_WITH_HUB */
    { "Syncing with Hub...", "Synchronisiere...", "Sync avec le Hub...", "Synchroniseren...", "Sincronizando...", "Sincronizzazione...", "מסנכרן עם הרכזת..." },
    /* STR_CONFIRM_PRESS_OK */
    { "CONFIRM? PRESS OK", "BESTAETIGEN? OK", "CONFIRMER? APPUYEZ OK", "BEVESTIGEN? DRUK OK", "CONFIRMAR? PULSE OK", "CONFERMA? PREMI OK", "לאשר? לחץ OK" },
    /* STR_ACTIVE */
    { "ACTIVE", "AKTIV", "ACTIF", "ACTIEF", "ACTIVO", "ATTIVO", "פעיל" },
    /* STR_PRESS_OK_TO_CONFIRM */
    { "Press OK or tap to confirm", "OK oder tippen zum Bestaetigen", "Appuyez OK pour confirmer", "Druk OK om te bevestigen", "Pulse OK para confirmar", "Premi OK per confermare", "לחץ OK או גע לאישור" },

    /* STR_SWITCHING_ACTIVITY */
    { "SWITCHING ACTIVITY", "AKTIVITAET WECHSELN", "CHANGEMENT D'ACTIVITE", "ACTIVITEIT WISSELEN", "CAMBIANDO ACTIVIDAD", "CAMBIO ATTIVITA", "מחליף פעילות" },
    /* STR_SWITCHING_TO */
    { "SWITCHING TO", "WECHSELN ZU", "PASSAGE A", "WISSELEN NAAR", "CAMBIANDO A", "PASSAGGIO A", "עובר אל" },
    /* STR_CONFIGURING_DEVICES */
    { "Configuring devices", "Geraete konfigurieren", "Configuration appareils", "Apparaten instellen", "Configurando equipos", "Configuro dispositivi", "מגדיר מכשירים" },
    /* STR_POWERING_OFF_ALL */
    { "Powering off all devices", "Alle Geraete ausschalten", "Extinction appareils", "Alle apparaten uitschakelen", "Apagando todos los equipos", "Spegnimento dispositivi", "מכבה מכשירים" },
    /* STR_EXECUTING_ACTIONS */
    { "Executing Actions", "Fuehre Aktionen aus", "Execution actions", "Acties uitvoeren", "Ejecutando acciones", "Esecuzione azioni", "מבצע פעולות" },
    /* STR_PLEASE_WAIT */
    { "Please wait...", "Bitte warten...", "Veuillez patienter...", "Even geduld...", "Por favor espere...", "Attendere...", "נא להמתין..." },
    /* STR_SCREEN_LOCKED_SWITCH */
    { "Screen locked during switch", "Bildschirm gesperrt", "Ecran verrouille", "Scherm vergrendeld", "Pantalla bloqueada", "Schermo bloccato", "המסך נעול בזמן המעבר" },

    /* STR_NO_DEVICES */
    { "No Devices", "Keine Geraete", "Aucun appareil", "Geen apparaten", "Sin dispositivos", "Nessun dispositivo", "אין מכשירים" },
    /* STR_NO_COMMANDS */
    { "No Commands", "Keine Befehle", "Aucune commande", "Geen opdrachten", "Sin comandos", "Nessun comando", "אין פקודות" },
    /* STR_CONFIGURE_IN_WEBUI */
    { "Configure in WebUI", "In WebUI einrichten", "Configurer dans WebUI", "Instellen in WebUI", "Configurar en WebUI", "Configura in WebUI", "הגדר בממשק האינטרנט" },
    /* STR_FOR_THIS_ACTIVITY */
    { "for this activity", "fuer diese Aktivitaet", "pour cette activite", "voor deze activiteit", "para esta actividad", "per questa attivita", "עבור פעילות זו" },

    /* STR_SYNC_CONFIG_TITLE */
    { "SYNCHRONIZING CONFIG", "CONFIG SYNCHRONISIEREN", "SYNCHRONISATION CONFIG", "CONFIG SYNCHRONISEREN", "SINCRONIZANDO CONFIG", "SINCRONIZZO CONFIG", "סנכרון הגדרות" },
    /* STR_UPDATING_FROM_HUB */
    { "UPDATING FROM HUB", "AKTUALISIERUNG VOM HUB", "MISE A JOUR DEPUIS HUB", "BIJWERKEN VAN HUB", "ACTUALIZANDO DESDE HUB", "AGGIORNAMENTO DA HUB", "מעדכן מהרכזת" },
    /* STR_SYNCING_ACTS_MAPS */
    { "Syncing activities & mappings...", "Sync Aktionen & Tasten...", "Sync activites & touches...", "Activiteiten synchroniseren...", "Sincronizando actividades...", "Sincronizzo attivita...", "מסנכרן פעילויות וכפתורים..." },
    /* STR_SCREEN_LOCKED_SYNC */
    { "Screen locked during sync", "Bildschirm gesperrt bei Sync", "Ecran verrouille pendant sync", "Scherm vergrendeld bij sync", "Pantalla bloqueada al sync", "Schermo bloccato in sync", "המסך נעול בזמן הסנכרון" },

    /* STR_OTA_TITLE */
    { "FIRMWARE OTA UPDATE", "FIRMWARE OTA UPDATE", "MISE A JOUR OTA", "FIRMWARE OTA UPDATE", "ACTUALIZACION FIRMWARE OTA", "AGGIORNAMENTO FIRMWARE OTA", "עדכון תוכנה אלחוטי" },
    /* STR_UPDATING_FIRMWARE */
    { "UPDATING FIRMWARE", "FIRMWARE WIRD AKTUALISIERT", "MISE A JOUR DU FIRMWARE", "FIRMWARE BIJWERKEN", "ACTUALIZANDO FIRMWARE", "AGGIORNAMENTO FIRMWARE", "מעדכן תוכנה" },
    /* STR_RECEIVING_OVER_RF */
    { "Receiving firmware over RF", "Empfange Firmware ueber RF", "Reception firmware via RF", "Firmware ontvangen via RF", "Recibiendo firmware por RF", "Ricezione firmware via RF", "מקבל תוכנה מהרכזת" },
    /* STR_DO_NOT_POWER_OFF */
    { "Do not power off remote or dock!", "Nicht ausschalten / abdocken!", "Ne pas eteindre ni retirer!", "Niet uitschakelen / loskoppelen!", "No apagar ni retirar de base!", "Non spegnere o sollevare!", "אין לכבות או להסיר מהמטען!" },
    /* STR_KEEP_CLOSE_TO_HUB */
    { "Keep remote close to Hub.", "Fernbedienung nah am Hub halten.", "Garder pres du Hub.", "Houd dicht bij de Hub.", "Mantenga cerca del Hub.", "Tieni vicino all'Hub.", "השאר את השלט קרוב לרכזת." },
    /* STR_UPDATE_IN_PROGRESS */
    { "Firmware update in progress", "Firmware-Update laeuft", "Mise a jour en cours", "Firmware-update bezig", "Actualizacion en curso", "Aggiornamento in corso", "עדכון התוכנה מתבצע" },

    /* STR_RF_HARDWARE_LINK */
    { "RF HARDWARE & LINK", "RF HARDWARE & STATUS", "MATERIEL RF & LIAISON", "RF HARDWARE & VERBINDING", "HARDWARE RF Y ENLACE", "HARDWARE RF E STATO", "חיבור אלחוטי" },
    /* STR_STATUS_PAIRED */
    { "Status: PAIRED TO HUB (OK)", "Status: GEKOPPELT (OK)", "Statut: APPAREILLE (OK)", "Status: GEKOPPELD (OK)", "Estado: VINCULADO (OK)", "Stato: ABBINATO (OK)", "מצב: מצומד לרכזת" },
    /* STR_STATUS_NOT_PAIRED */
    { "Status: NOT PAIRED", "Status: NICHT GEKOPPELT", "Statut: NON PAIRE", "Status: NIET GEKOPPELD", "Estado: NO VINCULADO", "Stato: NON ABBINATO", "מצב: לא מצומד" },
    /* STR_STATUS_PAIRING */
    { "Status: PAIRING IN PROGRESS...", "Status: KOPPLUNG LAEUFT...", "Statut: PAIRAGE EN COURS...", "Status: KOPPELEN BEZIG...", "Estado: VINCULANDO...", "Stato: ABBINAMENTO IN CORSO...", "מצב: מצמד כעת..." },
    /* STR_STATUS_FAILED */
    { "Status: PAIRING FAILED / TIMEOUT", "Status: KOPPLUNG FEHLGESCHLAGEN", "Statut: ECHEC DU PAIRAGE", "Status: KOPPELEN MISLUKT", "Estado: ERROR DE VINCULACION", "Stato: ABBINAMENTO FALLITO", "מצב: הצימוד נכשל" },
    /* STR_UNPAIR_CONFIRM */
    { "UNPAIR CONFIRMATION", "ENTKOPPLUNG BESTAETIGEN", "CONFIRMER DISSOCIATION", "ONTKOPPELEN BEVESTIGEN", "CONFIRMAR DESVINCULACION", "CONFERMA DISACCOPPIAMENTO", "אישור ביטול צימוד" },
    /* STR_WIPE_BONDING_CONF */
    { "Wipe bonding & local config?", "Kopplung & Config loeschen?", "Effacer liaison et config?", "Koppeling & config wissen?", "Borrar vinculo y config?", "Cancella associazione e config?", "למחוק צימוד והגדרות מקומיות?" },
    /* STR_CONFIRM_UNPAIR */
    { "Confirm Unpair & Wipe", "Entkoppeln & Loeschen", "Confirmer et effacer", "Ontkoppelen & wissen", "Confirmar desvincular", "Conferma e dissocia", "בטל צימוד ומחק" },
    /* STR_CANCEL */
    { "Cancel", "Abbrechen", "Annuler", "Annuleren", "Cancelar", "Annulla", "ביטול" },
    /* STR_STOP_PAIRING */
    { "Stop Pairing", "Kopplung stoppen", "Arreter pairage", "Koppelen stoppen", "Detener vinculacion", "Interrompi abbinamento", "עצור צימוד" },
    /* STR_UNPAIR_FROM_HUB */
    { "Unpair from Hub", "Vom Hub trennen", "Dissocier du Hub", "Ontkoppelen van Hub", "Desvincular del Hub", "Disassocia dall'Hub", "בטל צימוד לרכזת" },
    /* STR_START_PAIRING */
    { "Start Pairing to Hub", "Mit Hub koppeln", "Lancer le pairage", "Koppelen met Hub", "Iniciar vinculacion", "Avvia abbinamento", "התחל צימוד לרכזת" },
    /* STR_REMOTE_NOT_PAIRED */
    { "REMOTE NOT PAIRED", "NICHT GEKOPPELT", "NON APPAREILLEE", "NIET GEKOPPELD", "MANDO NO VINCULADO", "TELECOMANDO NON ABBINATO", "השלט אינו מצומד" },
    /* STR_CONNECT_WITH_HUB */
    { "Connect with Harmony Hub", "Mit Harmony Hub verbinden", "Connecter au Harmony Hub", "Verbind met Harmony Hub", "Conectar con Harmony Hub", "Connetti con Harmony Hub", "התחבר לרכזת Harmony" },
    /* STR_CONTROL_ACTS_DEVS */
    { "to control activities & devices.", "fuer Aktionen und Geraete.", "pour gerer les activites.", "voor activiteiten & apparaten.", "para controlar dispositivos.", "per controllare dispositivi.", "לשליטה בפעילויות ומכשירים." },
    /* STR_TAP_BUTTON_TO_PAIR */
    { "Tap button below to pair:", "Unten tippen zum Koppeln:", "Toucher ci-dessous pour pairer:", "Tik hieronder om te koppelen:", "Toque abajo para vincular:", "Tocca sotto per abbinare:", "גע בכפתור למטה לצימוד:" },
    /* STR_PAIR_TO_HUB */
    { "PAIR TO HUB", "MIT HUB KOPPELN", "PAIRER AU HUB", "KOPPELEN MET HUB", "VINCULAR AL HUB", "ABBINA ALL'HUB", "צמד לרכזת" },
    /* STR_HOLD_KEYS_TO_PAIR */
    { "or hold Exit + Menu for 3 s", "oder Exit + Menu 3 s halten", "ou Exit + Menu pendant 3 s", "of houd Exit + Menu 3 s vast", "o mantenga Exit + Menu 3 s", "o tieni Exit + Menu per 3 s", "או החזק Exit + Menu ל־3 שנ׳" },

    /* STR_CAT_CONFIG */
    { "CONFIG", "CONFIG", "CONFIG", "CONFIG", "CONFIG", "CONFIG", "כללי" },
    /* STR_CAT_CONFIG_DESC */
    { "Confirm switch, language, sync", "Bestaetigen, Sprache, Sync", "Confirmer, langue, sync", "Bevestigen, taal, sync", "Confirmar, idioma, sync", "Conferma, lingua, sync", "אישור מעבר, שפה וסנכרון" },
    /* STR_CAT_DISPLAY */
    { "DISPLAY", "DISPLAY", "AFFICHAGE", "SCHERM", "PANTALLA", "SCHERMO", "תצוגה" },
    /* STR_CAT_DISPLAY_DESC */
    { "Brightness, timeout, night", "Helligkeit, Timeout, Nacht", "Luminosite, delai, nuit", "Helderheid, time-out, nacht", "Brillo, espera, noche", "Luminosita, timeout, notte", "בהירות, כיבוי מסך ולילה" },
    /* STR_CAT_TOUCH */
    { "TOUCH", "TOUCH", "TACTILE", "AANRAKING", "TACTIL", "TOUCH", "מגע" },
    /* STR_CAT_TOUCH_DESC */
    { "Sensitivity, nav buttons", "Empfindlichkeit, Tasten", "Sensibilite, touches nav", "Gevoeligheid, navigatie", "Sensibilidad, navegacion", "Sensibilita, navigazione", "רגישות, ניווט וכפתורים" },
    /* STR_CAT_POWER */
    { "POWER", "POWER", "ALIMENTATION", "ENERGIE", "ENERGIA", "ALIMENTAZIONE", "סוללה ושינה" },
    /* STR_CAT_POWER_DESC */
    { "Tilt wake, battery, suspend", "Bewegung, Akku, Ruhezustand", "Mouvement, batterie, veille", "Beweging, batterij, slaap", "Giroscopio, bateria, suspender", "Movimento, batteria, sospendi", "התעוררות, סוללה ושינה" },
    /* STR_CAT_SYSTEM */
    { "SYSTEM", "SYSTEM", "SYSTEME", "SYSTEEM", "SISTEMA", "SISTEMA", "מערכת" },
    /* STR_CAT_SYSTEM_DESC */
    { "Pairing, reboot, reset", "Pairing, Neustart, Reset", "Pairage, redemarrage, reset", "Koppelen, herstarten, reset", "Vinculo, reiniciar, reset", "Abbinamento, riavvio, reset", "צימוד, אתחול ואיפוס" },
    /* STR_CAT_UPDATE */
    { "FIRMWARE UPDATE", "FIRMWARE UPDATE", "MISE A JOUR", "FIRMWARE UPDATE", "ACTUALIZAR FIRMWARE", "AGGIORNAMENTO FIRMWARE", "עדכון תוכנה" },
    /* STR_CAT_UPDATE_DESC */
    { "Software update & OTA transfer", "Software-Update & OTA-Sync", "Mise a jour & transfert OTA", "Software-update & OTA", "Actualizacion & OTA", "Aggiornamento e OTA", "עדכון והעברה אלחוטית" },

    /* STR_CONFIRM_SWITCH */
    { "Confirm Switch", "Umschalten bestaetigen", "Confirmer changement", "Wisselen bevestigen", "Confirmar cambio", "Conferma cambio", "אישור מעבר" },
    /* STR_CONFIRM_PROMPT */
    { "PROMPT", "FRAGEN", "CONFIRMER", "VRAGEN", "AVISO", "CHIEDI", "שאל" },
    /* STR_CONFIRM_INSTANT */
    { "INSTANT", "SOFORT", "DIRECT", "DIRECT", "DIRECTO", "SUBITO", "מיידי" },
    /* STR_LANGUAGE */
    { "Language", "Sprache", "Langue", "Taal", "Idioma", "Lingua", "שפה" },
    /* STR_SYNC_CONFIG_HUB */
    { "Sync Config from Hub", "Config vom Hub holen", "Sync config depuis Hub", "Config van Hub ophalen", "Sincronizar del Hub", "Sincronizza da Hub", "סנכרון מהרכזת" },

    /* STR_DISPLAY_BRIGHTNESS */
    { "Display Brightness", "Display-Helligkeit", "Luminosite ecran", "Schermhelderheid", "Brillo de pantalla", "Luminosita schermo", "בהירות המסך" },
    /* STR_DISPLAY_TIMEOUT */
    { "Display Timeout", "Display-Timeout", "Delai d'extinction", "Scherm time-out", "Tiempo de espera", "Timeout schermo", "כיבוי המסך" },
    /* STR_BTN_BACKLIGHT */
    { "Button Backlight", "Tastenbeleuchtung", "Eclairage touches", "Knopverlichting", "Luz de botones", "Retroilluminazione tasti", "תאורת כפתורים" },
    /* STR_NIGHT_START */
    { "Night Starts", "Nacht beginnt", "Debut nuit", "Nacht begint", "Inicio noche", "Inizio notte", "תחילת הלילה" },
    /* STR_NIGHT_END */
    { "Night Ends", "Nacht endet", "Fin nuit", "Nacht eindigt", "Fin noche", "Fine notte", "סיום הלילה" },
    /* STR_DISPLAY_THEME */
    { "Theme", "Design", "Theme", "Thema", "Tema", "Tema", "ערכת נושא" },
    /* STR_HOME_LAYOUT */
    { "Home Layout", "Startseite", "Accueil", "Startscherm", "Inicio", "Home", "פריסת הבית" },
    /* STR_CLEAN_WAKE */
    { "Clean Wake", "Sauberes Aufwachen", "Reveil sans neige", "Schoon ontwaken", "Encendido limpio", "Risveglio pulito", "הדלקה חלקה" },
    /* STR_FONT_SIZE */
    { "Font Size", "Schriftgroesse", "Taille police", "Lettergrootte", "Tamano fuente", "Dim. carattere", "גודל גופן" },
    /* STR_FONT_NORMAL */
    { "NORMAL", "NORMAL", "NORMAL", "NORMAAL", "NORMAL", "NORMALE", "רגיל" },
    /* STR_FONT_LARGE */
    { "LARGE", "GROSS", "GRAND", "GROOT", "GRANDE", "GRANDE", "גדול" },
    /* STR_FONT_XLARGE */
    { "X-LARGE", "SEHR GROSS", "TRES GRAND", "EXTRA GROOT", "MUY GRANDE", "MOLTO GRANDE", "גדול מאוד" },
    /* STR_ROW_SIZE */
    { "Row Height", "Zeilenhoehe", "Hauteur lignes", "Rijhoogte", "Altura filas", "Altezza righe", "גובה שורות" },
    /* STR_NUMPAD_ENABLE */
    { "Number Pad", "Ziffernblock", "Pave numerique", "Numeriek blok", "Teclado num.", "Tastierino", "לוח מספרים" },
    /* STR_ACTIVITY_ORDER */
    { "Activity Order", "Reihenfolge", "Ordre", "Volgorde", "Orden", "Ordine", "סדר פעילויות" },

    /* STR_TOUCHSCREEN */
    { "Touchscreen", "Touchscreen", "Ecran tactile", "Touchscreen", "Pantalla tactil", "Touchscreen", "מסך מגע" },
    /* STR_CAP_BUTTONS */
    { "Capacitive Buttons", "Sensortasten", "Touches capacitives", "Sensorknoppen", "Botones capacitivos", "Tasti capacitivi", "כפתורי מגע" },
    /* STR_TOUCH_SENSITIVITY */
    { "Touch Sensitivity", "Touch-Empfindlichkeit", "Sensibilite tactile", "Aanraakgevoeligheid", "Sensibilidad tactil", "Sensibilita tocco", "רגישות מגע" },
    /* STR_PHYSICAL_NAV */
    { "Physical Button Nav", "Physische Tasten-Nav", "Nav par touches", "Fysieke knoppennav.", "Nav botones fisicos", "Nav tasti fisici", "ניווט בכפתורים" },
    /* STR_HAPTIC_FEEDBACK */
    { "Vibration", "Vibration", "Vibration", "Trillen", "Vibracion", "Vibrazione", "רטט" },

    /* STR_TILT_WAKE */
    { "Tilt / Pickup Wake", "Beim Anheben wecken", "Reveil au mouvement", "Ontwaken bij optillen", "Encender al mover", "Risveglio al movimento", "התעוררות בהרמה" },
    /* STR_DEEP_STANDBY */
    { "Deep Standby", "Tiefschlaf", "Veille profonde", "Diepe slaapstand", "Suspension profunda", "Sospensione profonda", "שינה עמוקה" },
    /* STR_BATTERY_LEVEL */
    { "Battery Level", "Akkustand", "Niveau batterie", "Batterijniveau", "Nivel de bateria", "Livello batteria", "רמת סוללה" },
    /* STR_BATTERY_DISPLAY */
    { "Battery display", "Batterieanzeige", "Affichage pile", "Batterijweergave", "Vista bateria", "Vista batteria", "תצוגת סוללה" },
    /* STR_BATTERY_ICON */
    { "Icon", "Symbol", "Icone", "Icoon", "Icono", "Icona", "סמל" },
    /* STR_BATTERY_PERCENT */
    { "Percent", "Prozent", "Pourcent", "Procent", "Porcentaje", "Percentuale", "אחוזים" },
    /* STR_BATTERY_VOLTAGE */
    { "Battery Voltage", "Akkuspannung", "Tension batterie", "Batterijspanning", "Voltaje de bateria", "Tensione batteria", "מתח סוללה" },
    /* STR_SUSPEND_RAM */
    { "Suspend to RAM", "Ruhezustand (RAM)", "Mettre en veille (RAM)", "Slaapstand (RAM)", "Suspender a RAM", "Sospendi in RAM", "כניסה לשינה" },

    /* STR_USB_ETHERNET */
    { "USB Ethernet", "USB-Ethernet", "Ethernet USB", "USB-ethernet", "Ethernet USB", "Ethernet USB", "רשת דרך USB" },
    /* STR_DEBUG_LOGGING */
    { "Debug Logging", "Debug-Protokoll", "Journal debogage", "Debug-logboek", "Registro depuracion", "Log di debug", "יומן אבחון" },
    /* STR_RF_PAIRING_LINK */
    { "RF Pairing & Link", "RF-Kopplung & Status", "Pairage RF & Statut", "RF-koppeling & status", "Vinculo RF y enlace", "Abbinamento RF & stato", "צימוד וחיבור" },
    /* STR_REBOOT_REMOTE */
    { "Reboot Remote", "Fernbedienung neustarten", "Redemarrer telecommande", "Afstandsbediening herstarten", "Reiniciar mando", "Riavvia telecomando", "אתחול השלט" },
    /* STR_FACTORY_RESET */
    { "Factory Reset", "Auf Werkseinstellungen", "Reinitialisation usine", "Fabrieksreset", "Restablecer fabrica", "Ripristino fabbrica", "שחזור למקור" },

    /* STR_PULL_FIRMWARE_OTA */
    { "Pull Firmware OTA from Hub", "OTA-Firmware vom Hub laden", "Telecharger OTA depuis Hub", "Firmware OTA van Hub laden", "Descargar OTA desde Hub", "Scarica OTA da Hub", "עדכון מהרכזת" },
    /* STR_CHECK_UPDATES */
    { "Check for Updates", "Nach Updates suchen", "Verifier mises a jour", "Zoeken naar updates", "Buscar actualizaciones", "Verifica aggiornamenti", "בדוק עדכונים" },

    /* STR_CANCEL_KEEP_SYSTEM */
    { "CANCEL - KEEP SYSTEM", "ABBRECHEN - BEIBEHALTEN", "ANNULER - GARDER SYSTEME", "ANNULEREN - BEHOUDEN", "CANCELAR - MANTENER", "ANNULLA - MANTIENI", "ביטול - השאר את המערכת" },
    /* STR_PROCEED_TO_RESET */
    { "PROCEED TO RESET >", "WEITER ZUM RESET >", "CONTINUER RESET >", "VERDER MET RESET >", "CONTINUAR RESET >", "PROCEDI AL RESET >", "המשך לשחזור >" },
    /* STR_NO_GO_BACK */
    { "NO, GO BACK", "NEIN, ZURUECK", "NON, RETOUR", "NEE, GA TERUG", "NO, VOLVER", "NO, TORNA INDIETRO", "לא, חזור" },
    /* STR_YES_RESET_REMOTE */
    { "YES, RESET REMOTE NOW", "JA, JETZT ZURUECKSETZEN", "OUI, REINITIALISER", "JA, NU RESETTEN", "SI, REINICIAR AHORA", "SI, RIPRISTINA ORA", "כן, שחזר כעת" },
    /* STR_CANCEL_DO_NOT_REBOOT */
    { "CANCEL - DO NOT REBOOT", "ABBRECHEN - NICHT NEUSTARTEN", "ANNULER - NE PAS REDEMARRER", "ANNULEREN - NIET HERSTARTEN", "CANCELAR - NO REINICIAR", "ANNULLA - NON RIAVVIARE", "ביטול - ללא אתחול" },
    /* STR_REBOOT_REMOTE_NOW */
    { "REBOOT REMOTE NOW", "JETZT NEUSTARTEN", "REDEMARRER MAINTENANT", "NU HERSTARTEN", "REINICIAR AHORA", "RIAVVIA ORA", "אתחל את השלט כעת" },
    /* STR_CANCEL_STAY_AWAKE */
    { "CANCEL - STAY AWAKE", "ABBRECHEN - WACH BLEIBEN", "ANNULER - RESTER ACTIF", "ANNULEREN - WAAK BLIJVEN", "CANCELAR - SEGUIR ACTIVO", "ANNULLA - RESTA ATTIVO", "ביטול - הישאר ער" },
    /* STR_SUSPEND_TO_RAM_NOW */
    { "SUSPEND TO RAM NOW", "JETZT IN RUHEZUSTAND", "METTRE EN VEILLE MAINTENANT", "NU NAAR SLAAPSTAND", "SUSPENDER AHORA", "SOSPENDI ORA", "כניסה לשינה כעת" },

    /* STR_NOTICE_NAV_MOVED */
    { "Screen nav moved to bottom buttons", "Nav auf untere Tasten gelegt", "Nav deplacee vers touches bas", "Nav naar onderste knoppen", "Nav movida a botones inferiores", "Nav spostata sui tasti inferiori", "הניווט עבר לכפתורים התחתונים" },
    /* STR_NOTICE_HUB_NOT_CONNECTED */
    { "Hub not connected", "Hub nicht verbunden", "Hub non connecte", "Hub niet verbonden", "Hub no conectado", "Hub non connesso", "אין חיבור לרכזת" },
    /* STR_NOTICE_SYNCING */
    { "Syncing config from Hub...", "Sync mit Hub...", "Sync depuis le Hub...", "Syncen vanaf Hub...", "Sincronizando del Hub...", "Sincronizzazione da Hub...", "מסנכרן הגדרות מהרכזת..." },
    /* STR_NOTICE_REBOOTING */
    { "Rebooting OS...", "Betriebssystem startet neu...", "Redemarrage du systeme...", "Systeem herstarten...", "Reiniciando SO...", "Riavvio del sistema...", "מאתחל מערכת..." },
    /* STR_NOTICE_RESTARTING */
    { "Restarting Remote...", "Fernbedienung startet neu...", "Redemarrage telecommande...", "Afstandsbediening herstart...", "Reiniciando mando...", "Riavvio telecomando...", "מפעיל מחדש את השלט..." },
    /* STR_NOTICE_RESTORING */
    { "Restoring stock & rebooting...", "Werkseinstellung & Neustart...", "Restauration Logitech...", "Herstellen en herstarten...", "Restaurando y reiniciando...", "Ripristino e riavvio...", "משחזר למקור ומאתחל..." },
    /* STR_NOTICE_LANG_CHANGED */
    { "Language changed", "Sprache geaendert", "Langue modifiee", "Taal gewijzigd", "Idioma cambiado", "Lingua modificata", "השפה שונתה" },
    /* STR_KEY_HINT_TITLE */
    { "Navigation moved", "Navigation geaendert", "Navigation deplacee", "Navigatie verplaatst", "Navegacion movida", "Navigazione spostata", "ניווט בשלט" },
    /* STR_KEY_HINT_ACTIVITIES */
    { "Activities key: activity list", "Aktivitaeten-Taste: Liste", "Touche Activites: liste", "Activiteiten-toets: lijst", "Tecla Actividades: lista", "Tasto Attivita: elenco", "כפתור פעילויות: רשימת פעילויות" },
    /* STR_KEY_HINT_DEVICES */
    { "Devices key: all devices", "Geraete-Taste: alle Geraete", "Touche Appareils: appareils", "Apparaten-toets: apparaten", "Tecla Dispositivos: todos", "Tasto Dispositivi: tutti", "כפתור מכשירים: כל המכשירים" },
    /* STR_KEY_HINT_OFF */
    { "Off key: power off", "Aus-Taste: ausschalten", "Touche Off: eteindre", "Uit-toets: uitschakelen", "Tecla Off: apagar", "Tasto Off: spegni", "כפתור Off: כיבוי" },
    /* STR_KEY_HINT_MENU */
    { "Gear or hold Activities: menu", "Zahnrad/Halten: Menue", "Engrenage/maintien: menu", "Tandwiel/vasthouden: menu", "Engranaje/mantener: menu", "Ingranaggio/tieni: menu", "גלגל שיניים או החזק פעילויות" },
    /* STR_KEY_HINT_DISMISS */
    { "Press any key to continue", "Taste druecken", "Appuyez sur une touche", "Druk op een toets", "Pulse una tecla", "Premi un tasto", "לחץ על כפתור להמשך" },
    /* STR_HUB_SILENT */
    { "HUB?", "HUB?", "HUB?", "HUB?", "HUB?", "HUB?", "רכזת?" },
    /* STR_LINK_TITLE */
    { "RF link to the Hub", "Funk zum Hub", "Liaison radio au Hub", "Radioverbinding met Hub", "Enlace de radio al Hub", "Collegamento radio all'Hub", "חיבור אלחוטי לרכזת" },
    /* STR_LINK_UP */
    { "Link up", "Verbunden", "Liaison active", "Verbonden", "Enlace activo", "Collegato", "חיבור פעיל" },
    /* STR_LINK_REPLIES */
    { "Hub replies", "Hub-Antworten", "Reponses du Hub", "Hub-antwoorden", "Respuestas del Hub", "Risposte dell'Hub", "תשובות מהרכזת" },
    /* STR_LINK_LAST_FRAME */
    { "Last from Hub", "Zuletzt vom Hub", "Dernier du Hub", "Laatst van Hub", "Ultimo del Hub", "Ultimo dall'Hub", "עדכון אחרון" },
    /* STR_LINK_LOST */
    { "Link lost", "Verbindung verloren", "Liaison perdue", "Verbinding verloren", "Enlace perdido", "Collegamento perso", "החיבור אבד" },
    /* STR_LINK_HUB_SILENT */
    { "Hub is not answering", "Hub antwortet nicht", "Le Hub ne repond pas", "Hub antwoordt niet", "El Hub no responde", "L'Hub non risponde", "הרכזת אינה מגיבה" },
    /* STR_HELP */
    { "Help", "Hilfe", "Aide", "Help", "Ayuda", "Aiuto", "עזרה" },
    /* STR_HELP_RESENDING */
    { "Re-sending commands...", "Sende Befehle erneut...", "Renvoi des commandes...", "Opdrachten opnieuw...", "Reenviando comandos...", "Reinvio dei comandi...", "שולח פקודות שוב..." },
    /* STR_HELP_IS_IT_ON */
    { "Is it on?", "Ist es an?", "Est-il allume ?", "Staat het aan?", "Esta encendido?", "E acceso?", "המכשיר פועל?" },
    /* STR_HELP_DEVICE_N_OF */
    { "Device %d of %d", "Geraet %d von %d", "Appareil %d sur %d", "Apparaat %d van %d", "Dispositivo %d de %d", "Dispositivo %d di %d", "מכשיר %d מתוך %d" },
    /* STR_YES */
    { "Yes", "Ja", "Oui", "Ja", "Si", "Si", "כן" },
    /* STR_NO */
    { "No", "Nein", "Non", "Nee", "No", "No", "לא" },
    /* STR_HELP_SWITCHED_ON */
    { "Switched on: %d", "Eingeschaltet: %d", "Allumes : %d", "Aangezet: %d", "Encendidos: %d", "Accesi: %d", "הופעלו: %d" },
    /* STR_HELP_ALL_ON */
    { "Everything should be on", "Alles sollte an sein", "Tout devrait etre allume", "Alles zou aan moeten staan", "Todo deberia estar encendido", "Tutto dovrebbe essere acceso", "כל המכשירים אמורים לפעול" },
    /* STR_HELP_BUSY */
    { "Hub is busy, try again", "Hub beschaeftigt", "Hub occupe, reessayez", "Hub bezig, probeer opnieuw", "Hub ocupado, reintente", "Hub occupato, riprova", "הרכזת עסוקה, נסה שוב" },
    /* STR_HELP_FAILED */
    { "Help could not run", "Hilfe nicht moeglich", "Aide impossible", "Help kon niet starten", "No se pudo ejecutar", "Aiuto non disponibile", "לא ניתן להפעיל עזרה" },
    /* STR_HELP_BACK_CLOSES */
    { "Back: close", "Zurueck: schliessen", "Retour : fermer", "Terug: sluiten", "Atras: cerrar", "Indietro: chiudi", "חזרה: סגירה" },
    /* STR_CHARGING */
    { "Charging", "Wird geladen", "En charge", "Opladen", "Cargando", "In carica", "בטעינה" },
    /* STR_NUMPAD */
    { "NUMBER PAD", "ZIFFERNBLOCK", "PAVE NUMERIQUE", "CIJFERBLOK", "TECLADO NUMERICO", "TASTIERINO", "לוח מספרים" },
    /* STR_NUMPAD_ENTER: the Enter key of the number pad, at most 6 letters */
    { "Enter", "Enter", "Entree", "Enter", "Intro", "Invio", "אישור" },
    /* STR_FAVORITES */
    { "FAVORITES", "FAVORITEN", "FAVORIS", "FAVORIETEN", "FAVORITOS", "PREFERITI", "מועדפים" },
    /* STR_CONFIRM_QUESTION */
    { "Confirm?", "Bestaetigen?", "Confirmer?", "Bevestigen?", "Confirmar?", "Conferma?", "לאשר?" },
    /* STR_PRESS_AGAIN_TO_CONFIRM */
    { "Press again to confirm", "Erneut druecken", "Appuyer encore", "Druk nogmaals", "Pulsa de nuevo", "Premi ancora", "לחץ שוב לאישור" },
    /* STR_GESTURES_HINT */
    { "Swipe or tap anywhere", "Ueberall wischen oder tippen", "Balayez ou touchez partout", "Veeg of tik waar je wilt", "Desliza o toca donde sea", "Scorri o tocca ovunque", "החלק או הקש בכל מקום" },
    /* STR_SLEEP_TIMER */
    { "Sleep Timer", "Sleep-Timer", "Minuterie", "Slaaptimer", "Temporizador", "Timer spegnimento", "טיימר כיבוי" },
    /* STR_SLEEP_NOT_SET */
    { "Not set", "Nicht gesetzt", "Non reglee", "Niet ingesteld", "Sin programar", "Non impostato", "לא הוגדר" },
    /* STR_SLEEP_OFF_IN */
    { "Off in %d min", "Aus in %d Min.", "Arret dans %d min", "Uit over %d min", "Apagado en %d min", "Spento tra %d min", "כיבוי בעוד %d דקות" },
    /* STR_SLEEP_CANCELLED */
    { "Timer cancelled", "Timer abgebrochen", "Minuterie annulee", "Timer geannuleerd", "Temporizador cancelado", "Timer annullato", "הטיימר בוטל" },
    /* STR_SLEEP_CANCEL */
    { "Cancel timer", "Timer abbrechen", "Annuler", "Timer annuleren", "Cancelar", "Annulla timer", "ביטול הטיימר" },
    /* STR_SLEEP_ASKING */
    { "Asking the Hub...", "Frage den Hub...", "Demande au Hub...", "Hub vragen...", "Consultando el Hub...", "Richiesta all'Hub...", "פונה לרכזת..." },
    /* STR_SLEEP_NO_ACTIVITY */
    { "No activity running", "Keine Aktivitaet aktiv", "Aucune activite", "Geen activiteit actief", "Ninguna actividad", "Nessuna attivita", "אין פעילות פועלת" },
    /* STR_SLEEP_FAILED */
    { "Timer could not be set", "Timer nicht moeglich", "Minuterie impossible", "Timer niet ingesteld", "No se pudo programar", "Timer non impostato", "הגדרת הטיימר נכשלה" },
    /* STR_SLEEP_OTHER_ACTIVITY */
    { "The activity changed", "Aktivitaet gewechselt", "L'activite a change", "Activiteit gewijzigd", "La actividad cambio", "Attivita cambiata", "הפעילות השתנתה" },
    /* STR_SLEEP_MINUTES */
    { "%d min", "%d Min.", "%d min", "%d min", "%d min", "%d min", "%d דק׳" },
    /* STR_SLEEP_HOURS */
    { "%d h", "%d Std.", "%d h", "%d u", "%d h", "%d h", "%d שע׳" },
    /* STR_SLEEP_HOURS_MINUTES */
    { "%d h %d", "%d Std. %d", "%d h %d", "%d u %d", "%d h %d", "%d h %d", "%d:%02d שע׳" },
    /* STR_DETAIL_BUSY_SUSPEND_AFTER_THE_TRANSFER */
    { "Busy: suspend after the transfer", "Busy: suspend after the transfer", "Busy: suspend after the transfer", "Busy: suspend after the transfer", "Busy: suspend after the transfer", "Busy: suspend after the transfer", "עסוק: שינה לאחר ההעברה" },
    /* STR_DETAIL_UNPLUG_USB_FIRST */
    { "Unplug USB first!", "Unplug USB first!", "Unplug USB first!", "Unplug USB first!", "Unplug USB first!", "Unplug USB first!", "נתק תחילה את כבל USB!" },
    /* STR_DETAIL_SUSPENDING_SYSTEM */
    { "Suspending system...", "Suspending system...", "Suspending system...", "Suspending system...", "Suspending system...", "Suspending system...", "נכנס לשינה..." },
    /* STR_DETAIL_FORMAT_UPDATE */
    { "[UPDATE]", "[UPDATE]", "[UPDATE]", "[UPDATE]", "[UPDATE]", "[UPDATE]", "[עדכון]" },
    /* STR_DETAIL_FORMAT_SYNC */
    { "[SYNC]", "[SYNC]", "[SYNC]", "[SYNC]", "[SYNC]", "[SYNC]", "[סנכרון]" },
    /* STR_DETAIL_REVERT_TO_STOCK_FIRMWARE */
    { "REVERT TO STOCK FIRMWARE", "REVERT TO STOCK FIRMWARE", "REVERT TO STOCK FIRMWARE", "REVERT TO STOCK FIRMWARE", "REVERT TO STOCK FIRMWARE", "REVERT TO STOCK FIRMWARE", "שחזור לתוכנת המקור" },
    /* STR_DETAIL_REMOVES_CUSTOM_SOFTWARE */
    { "Removes custom software", "Removes custom software", "Removes custom software", "Removes custom software", "Removes custom software", "Removes custom software", "מסיר את התוכנה המותאמת" },
    /* STR_DETAIL_AND_RESTORES_OFFICIAL_LOGITECH_UI */
    { "and restores official Logitech UI.", "and restores official Logitech UI.", "and restores official Logitech UI.", "and restores official Logitech UI.", "and restores official Logitech UI.", "and restores official Logitech UI.", "ומחזיר את ממשק Logitech." },
    /* STR_DETAIL_DELETES_SETTINGS_HUB_NAMES */
    { "Deletes settings, Hub names,", "Deletes settings, Hub names,", "Deletes settings, Hub names,", "Deletes settings, Hub names,", "Deletes settings, Hub names,", "Deletes settings, Hub names,", "מוחק הגדרות ושמות מהרכזת," },
    /* STR_DETAIL_LOGS_AND_SSH_KEYS */
    { "logs and SSH keys.", "logs and SSH keys.", "logs and SSH keys.", "logs and SSH keys.", "logs and SSH keys.", "logs and SSH keys.", "יומנים ומפתחות SSH." },
    /* STR_DETAIL_ARE_YOU_ABSOLUTELY_SURE */
    { "ARE YOU ABSOLUTELY SURE?", "ARE YOU ABSOLUTELY SURE?", "ARE YOU ABSOLUTELY SURE?", "ARE YOU ABSOLUTELY SURE?", "ARE YOU ABSOLUTELY SURE?", "ARE YOU ABSOLUTELY SURE?", "האם אתה בטוח?" },
    /* STR_DETAIL_REMOTE_WILL_RESTORE_STOCK_STARTUP */
    { "Remote will restore stock startup,", "Remote will restore stock startup,", "Remote will restore stock startup,", "Remote will restore stock startup,", "Remote will restore stock startup,", "Remote will restore stock startup,", "השלט יחזיר את אתחול המקור," },
    /* STR_DETAIL_SYNC_FLASH_AND_REBOOT_TO_LOGITECH */
    { "sync flash, and reboot to Logitech.", "sync flash, and reboot to Logitech.", "sync flash, and reboot to Logitech.", "sync flash, and reboot to Logitech.", "sync flash, and reboot to Logitech.", "sync flash, and reboot to Logitech.", "ישמור ויעבור לתוכנת Logitech." },
    /* STR_DETAIL_THE_RF_PAIRING_IS_KEPT */
    { "The RF pairing is kept.", "The RF pairing is kept.", "The RF pairing is kept.", "The RF pairing is kept.", "The RF pairing is kept.", "The RF pairing is kept.", "הצימוד האלחוטי נשמר." },
    /* STR_DETAIL_DEVICE_REBOOTS_IMMEDIATELY */
    { "Device reboots immediately.", "Device reboots immediately.", "Device reboots immediately.", "Device reboots immediately.", "Device reboots immediately.", "Device reboots immediately.", "השלט יאתחל מייד." },
    /* STR_DETAIL_RESTART_REMOTE_CLEANLY */
    { "Restart remote cleanly.", "Restart remote cleanly.", "Restart remote cleanly.", "Restart remote cleanly.", "Restart remote cleanly.", "Restart remote cleanly.", "הפעלה מחדש של השלט." },
    /* STR_DETAIL_SAVED_CONFIGS_AND_PAIRED_HUB */
    { "Saved configs and paired Hub", "Saved configs and paired Hub", "Saved configs and paired Hub", "Saved configs and paired Hub", "Saved configs and paired Hub", "Saved configs and paired Hub", "ההגדרות והחיבור לרכזת" },
    /* STR_DETAIL_CONNECTION_WILL_BE_RESTORED */
    { "connection will be restored.", "connection will be restored.", "connection will be restored.", "connection will be restored.", "connection will be restored.", "connection will be restored.", "יישמרו לאחר ההפעלה." },
    /* STR_DETAIL_DEVICE_REBOOTS_IN_A_FEW_SECONDS */
    { "Device reboots in a few seconds.", "Device reboots in a few seconds.", "Device reboots in a few seconds.", "Device reboots in a few seconds.", "Device reboots in a few seconds.", "Device reboots in a few seconds.", "השלט יאתחל בעוד כמה שניות." },
    /* STR_DETAIL_SUSPEND_TO_RAM */
    { "SUSPEND TO RAM", "SUSPEND TO RAM", "SUSPEND TO RAM", "SUSPEND TO RAM", "SUSPEND TO RAM", "SUSPEND TO RAM", "כניסה לשינה" },
    /* STR_DETAIL_SUSPENDS_LINUX_KERNEL_TO_RAM */
    { "Suspends Linux kernel to RAM.", "Suspends Linux kernel to RAM.", "Suspends Linux kernel to RAM.", "Suspends Linux kernel to RAM.", "Suspends Linux kernel to RAM.", "Suspends Linux kernel to RAM.", "משהה את המערכת לחיסכון." },
    /* STR_DETAIL_WAKES_ON_MOTION_OR_BUTTON */
    { "Wakes on motion or button.", "Wakes on motion or button.", "Wakes on motion or button.", "Wakes on motion or button.", "Wakes on motion or button.", "Wakes on motion or button.", "מתעורר בתנועה או בכפתור." },
    /* STR_DETAIL_NOTICE_UNPLUG_USB_TO_SUSPEND */
    { "Notice: Unplug USB to suspend!", "Notice: Unplug USB to suspend!", "Notice: Unplug USB to suspend!", "Notice: Unplug USB to suspend!", "Notice: Unplug USB to suspend!", "Notice: Unplug USB to suspend!", "נתק USB כדי להיכנס לשינה!" },
    /* STR_DETAIL_USB_CHARGING_REJECTS_RAM_SLEEP */
    { "(USB charging rejects RAM sleep)", "(USB charging rejects RAM sleep)", "(USB charging rejects RAM sleep)", "(USB charging rejects RAM sleep)", "(USB charging rejects RAM sleep)", "(USB charging rejects RAM sleep)", "אין שינה עמוקה בחיבור USB." },
    /* STR_DETAIL_SUSPENDING_IN_D_SECONDS */
    { "Suspending in %d seconds...", "Suspending in %d seconds...", "Suspending in %d seconds...", "Suspending in %d seconds...", "Suspending in %d seconds...", "Suspending in %d seconds...", "שינה בעוד %d שניות..." },
    /* STR_DETAIL_PUT_REMOTE_DOWN_ON_TABLE */
    { "Put remote down on table.", "Put remote down on table.", "Put remote down on table.", "Put remote down on table.", "Put remote down on table.", "Put remote down on table.", "הנח את השלט על השולחן." },
    /* STR_DETAIL_REMOTE_SW_V_S */
    { "Remote SW: v%s", "Remote SW: v%s", "Remote SW: v%s", "Remote SW: v%s", "Remote SW: v%s", "Remote SW: v%s", "גרסת שלט: %s" },
    /* STR_DETAIL_HUB_IMAGE_S_READY */
    { "Hub Image: %s [READY]", "Hub Image: %s [READY]", "Hub Image: %s [READY]", "Hub Image: %s [READY]", "Hub Image: %s [READY]", "Hub Image: %s [READY]", "עדכון: %s [מוכן]" },
    /* STR_DETAIL_HUB_IMAGE_UP_TO_DATE */
    { "Hub Image: [UP TO DATE]", "Hub Image: [UP TO DATE]", "Hub Image: [UP TO DATE]", "Hub Image: [UP TO DATE]", "Hub Image: [UP TO DATE]", "Hub Image: [UP TO DATE]", "תוכנה: [מעודכנת]" },
    /* STR_DETAIL_BATTERY_D_S */
    { "Battery: %d%% (%s)", "Battery: %d%% (%s)", "Battery: %d%% (%s)", "Battery: %d%% (%s)", "Battery: %d%% (%s)", "Battery: %d%% (%s)", "סוללה: %d%% (%s)" },
    /* STR_DETAIL_CHARGING */
    { "Charging", "Charging", "Charging", "Charging", "Charging", "Charging", "בטעינה" },
    /* STR_DETAIL_READY */
    { "Ready", "Ready", "Ready", "Ready", "Ready", "Ready", "מוכן" },
    /* STR_DETAIL_REQ_40 */
    { "Req >=40%", "Req >=40%", "Req >=40%", "Req >=40%", "Req >=40%", "Req >=40%", "נדרש 40%" },
    /* STR_DETAIL_MOST_USED */
    { "MOST USED", "MOST USED", "MOST USED", "MOST USED", "MOST USED", "MOST USED", "נפוצות" },
    /* STR_DETAIL_YOURS */
    { "YOURS", "YOURS", "YOURS", "YOURS", "YOURS", "YOURS", "שלך" },
    /* STR_DETAIL_THEME */
    { "THEME", "THEME", "THEME", "THEME", "THEME", "THEME", "לפי ערכה" },
    /* STR_DETAIL_LIST */
    { "LIST", "LIST", "LIST", "LIST", "LIST", "LIST", "רשימה" },
    /* STR_DETAIL_GRID */
    { "GRID", "GRID", "GRID", "GRID", "GRID", "GRID", "רשת" },
    /* STR_DETAIL_CAROUSEL */
    { "CAROUSEL", "CAROUSEL", "CAROUSEL", "CAROUSEL", "CAROUSEL", "CAROUSEL", "קרוסלה" },
    /* STR_DETAIL_FORMAT_LVL_D */
    { "[ LVL %d ]", "[ LVL %d ]", "[ LVL %d ]", "[ LVL %d ]", "[ LVL %d ]", "[ LVL %d ]", "[ רמה %d ]" },
    /* STR_DETAIL_FORMAT_DS */
    { "[ %ds ]", "[ %ds ]", "[ %ds ]", "[ %ds ]", "[ %ds ]", "[ %ds ]", "[ %d שנ׳ ]" },
    /* STR_DETAIL_OFF */
    { "OFF", "OFF", "OFF", "OFF", "OFF", "OFF", "כבוי" },
    /* STR_DETAIL_ON */
    { "ON", "ON", "ON", "ON", "ON", "ON", "פעיל" },
    /* STR_DETAIL_NIGHT */
    { "NIGHT", "NIGHT", "NIGHT", "NIGHT", "NIGHT", "NIGHT", "בלילה" },
    /* STR_DETAIL_LOW */
    { "LOW", "LOW", "LOW", "LOW", "LOW", "LOW", "נמוכה" },
    /* STR_DETAIL_NORMAL */
    { "NORMAL", "NORMAL", "NORMAL", "NORMAL", "NORMAL", "NORMAL", "רגילה" },
    /* STR_DETAIL_HIGH */
    { "HIGH", "HIGH", "HIGH", "HIGH", "HIGH", "HIGH", "גבוהה" },
    /* STR_DETAIL_FORMAT_OFF */
    { "[ OFF ]", "[ OFF ]", "[ OFF ]", "[ OFF ]", "[ OFF ]", "[ OFF ]", "[ כבוי ]" },
    /* STR_DETAIL_FORMAT_NEVER */
    { "[ NEVER ]", "[ NEVER ]", "[ NEVER ]", "[ NEVER ]", "[ NEVER ]", "[ NEVER ]", "[ לעולם לא ]" },
    /* STR_DETAIL_FORMAT_AT_ONCE */
    { "[ AT ONCE ]", "[ AT ONCE ]", "[ AT ONCE ]", "[ AT ONCE ]", "[ AT ONCE ]", "[ AT ONCE ]", "[ מייד ]" },
    /* STR_DETAIL_FORMAT_DM */
    { "[ %dm ]", "[ %dm ]", "[ %dm ]", "[ %dm ]", "[ %dm ]", "[ %dm ]", "[ %d דק׳ ]" },
    /* STR_DETAIL_FORMAT_SLEEP */
    { "[ SLEEP ]", "[ SLEEP ]", "[ SLEEP ]", "[ SLEEP ]", "[ SLEEP ]", "[ SLEEP ]", "[ שינה ]" },
    /* STR_DETAIL_LINKED */
    { "LINKED", "LINKED", "LINKED", "LINKED", "LINKED", "LINKED", "מחובר" },
    /* STR_DETAIL_OPEN */
    { "OPEN", "OPEN", "OPEN", "OPEN", "OPEN", "OPEN", "פתוח" },
    /* STR_DETAIL_FORMAT_REBOOT */
    { "[ REBOOT ]", "[ REBOOT ]", "[ REBOOT ]", "[ REBOOT ]", "[ REBOOT ]", "[ REBOOT ]", "[ אתחול ]" },
    /* STR_DETAIL_FORMAT_REVERT */
    { "[ REVERT ]", "[ REVERT ]", "[ REVERT ]", "[ REVERT ]", "[ REVERT ]", "[ REVERT ]", "[ שחזור ]" },
    /* STR_THEME_MANUAL */
    { "Manual theme", "Manuelles Design", "Theme manuel", "Handmatig thema", "Tema manual", "Tema manuale", "ערכה ידנית" },
    /* STR_THEME_AUTO */
    { "Auto switch", "Automatisch", "Automatique", "Automatisch", "Automatico", "Automatico", "החלפה אוטומטית" },
    /* STR_THEME_DAY */
    { "Day theme", "Tagdesign", "Theme de jour", "Dagthema", "Tema de dia", "Tema giorno", "ערכת יום" },
    /* STR_THEME_NIGHT */
    { "Night theme", "Nachtdesign", "Theme de nuit", "Nachtthema", "Tema de noche", "Tema notte", "ערכת לילה" },
    /* STR_THEME_ON */
    { "ON", "EIN", "ACTIF", "AAN", "SI", "SI", "פעיל" },
    /* STR_THEME_OFF */
    { "OFF", "AUS", "INACTIF", "UIT", "NO", "NO", "כבוי" },
    /* STR_HOME_KEY */
    { "Home key", "Home-Taste", "Touche Accueil", "Home-toets", "Tecla Inicio", "Tasto Home", "כפתור הבית" },

    /* STR_KEY_HINT_HOME_ACTIVITIES */
    { "Home key: activity list", "Home-Taste: Liste", "Touche Accueil: liste", "Home-toets: activiteiten", "Tecla Inicio: actividades", "Tasto Home: attivita", "כפתור הבית: רשימת פעילויות" },

    /* STR_ORIGINAL_MENU */
    { "MENU", "MENUE", "MENU", "MENU", "MENU", "MENU", "תפריט" },
    /* STR_EDIT_WEBUI */
    { "Edit in WebUI", "In WebUI bearbeiten", "Modifier via WebUI", "Bewerken in WebUI", "Editar en WebUI", "Modifica in WebUI", "עריכה בממשק האינטרנט" },
    /* STR_EDIT_WEBUI_NOTICE */
    { "Edit activities in the hub WebUI", "Aktivitaeten in der Hub-WebUI bearbeiten", "Modifier les activites via WebUI", "Bewerk activiteiten in de hub-WebUI", "Editar actividades en la WebUI del hub", "Modifica attivita nella WebUI del hub", "עריכת פעילויות בממשק האינטרנט של הרכזת" },
    /* STR_ORIGINAL_MENU_HINT */
    { "Footer or hold Activities: menu", "Fussleiste/Halten: Menue", "Pied/maintien: menu", "Voetbalk/vasthouden: menu", "Pie/mantener: menu", "Barra/tieni: menu", "תפריט: למטה או לחיצה ארוכה על פעילויות" },
    /* STR_NO_GESTURES */
    { "No gestures configured", "Keine Gesten konfiguriert", "Aucun geste configure", "Geen gebaren ingesteld", "Sin gestos configurados", "Nessun gesto configurato", "לא הוגדרו מחוות" },

    /* STR_ORIGINAL_GESTURE_PAGE */
    { "Gestures", "Gesten", "Gestes", "Gebaren", "Gestos", "Gesti", "מחוות" },

    /* STR_SAVER */
    { "Screensaver", "Bildschirmschoner", "Ecran de veille", "Schermbeveiliging", "Salvapantallas", "Salvaschermo", "שומר מסך" },
    /* STR_SAVER_STYLE */
    { "Style", "Stil", "Style", "Stijl", "Estilo", "Stile", "סגנון" },
    /* STR_SAVER_DELAY */
    { "Charging delay", "Lade-Wartezeit", "Delai en charge", "Wachttijd laden", "Espera en carga", "Attesa in carica", "המתנה בטעינה" },
    /* STR_SAVER_DIM */
    { "Dim level", "Dimmstufe", "Luminosite faible", "Dimniveau", "Nivel tenue", "Luminosita tenue", "בהירות עמומה" },
    /* STR_SAVER_TEST */
    { "Test now", "Jetzt testen", "Tester maintenant", "Nu testen", "Probar ahora", "Prova ora", "בדיקה מיידית" },
    /* STR_SAVER_BUSY */
    { "Unavailable while busy", "Bei Aktivitaet nicht verfuegbar", "Indisponible pendant une action", "Niet beschikbaar tijdens actie", "No disponible durante una accion", "Non disponibile durante azione", "לא זמין בזמן פעולה" },
    /* STR_SAVER_STYLE_0 */
    { "Classic", "Klassisch", "Classique", "Klassiek", "Clasico", "Classico", "קלאסי" },
    /* STR_SAVER_STYLE_1 */
    { "Stacked", "Gestapelt", "Empile", "Gestapeld", "Apilado", "Impilato", "שתי שורות" },
    /* STR_SAVER_STYLE_2 */
    { "Analog", "Analog", "Analogique", "Analoog", "Analogico", "Analogico", "מחוגים" },
    /* STR_SAVER_STYLE_3 */
    { "Amber", "Bernstein", "Ambre", "Amber", "Ambar", "Ambra", "ענבר" },
    /* STR_SAVER_STYLE_4 */
    { "Digital", "Digital", "Numerique", "Digitaal", "Digital", "Digitale", "דיגיטלי" },
    /* STR_SAVER_STYLE_5 */
    { "Calendar", "Kalender", "Calendrier", "Kalender", "Calendario", "Calendario", "תאריך" },
    /* STR_SAVER_STYLE_6 */
    { "Tiles", "Kacheln", "Tuiles", "Tegels", "Mosaico", "Riquadri", "אריחים" },
    /* STR_SAVER_DAY_0 */
    { "Sunday", "Sonntag", "Dimanche", "Zondag", "Domingo", "Domenica", "יום ראשון" },
    /* STR_SAVER_DAY_1 */
    { "Monday", "Montag", "Lundi", "Maandag", "Lunes", "Lunedi", "יום שני" },
    /* STR_SAVER_DAY_2 */
    { "Tuesday", "Dienstag", "Mardi", "Dinsdag", "Martes", "Martedi", "יום שלישי" },
    /* STR_SAVER_DAY_3 */
    { "Wednesday", "Mittwoch", "Mercredi", "Woensdag", "Miercoles", "Mercoledi", "יום רביעי" },
    /* STR_SAVER_DAY_4 */
    { "Thursday", "Donnerstag", "Jeudi", "Donderdag", "Jueves", "Giovedi", "יום חמישי" },
    /* STR_SAVER_DAY_5 */
    { "Friday", "Freitag", "Vendredi", "Vrijdag", "Viernes", "Venerdi", "יום שישי" },
    /* STR_SAVER_DAY_6 */
    { "Saturday", "Samstag", "Samedi", "Zaterdag", "Sabado", "Sabato", "יום שבת" },
    /* STR_SAVER_MONTH_0 */
    { "January", "Januar", "Janvier", "Januari", "Enero", "Gennaio", "ינואר" },
    /* STR_SAVER_MONTH_1 */
    { "February", "Februar", "Fevrier", "Februari", "Febrero", "Febbraio", "פברואר" },
    /* STR_SAVER_MONTH_2 */
    { "March", "Maerz", "Mars", "Maart", "Marzo", "Marzo", "מרץ" },
    /* STR_SAVER_MONTH_3 */
    { "April", "April", "Avril", "April", "Abril", "Aprile", "אפריל" },
    /* STR_SAVER_MONTH_4 */
    { "May", "Mai", "Mai", "Mei", "Mayo", "Maggio", "מאי" },
    /* STR_SAVER_MONTH_5 */
    { "June", "Juni", "Juin", "Juni", "Junio", "Giugno", "יוני" },
    /* STR_SAVER_MONTH_6 */
    { "July", "Juli", "Juillet", "Juli", "Julio", "Luglio", "יולי" },
    /* STR_SAVER_MONTH_7 */
    { "August", "August", "Aout", "Augustus", "Agosto", "Agosto", "אוגוסט" },
    /* STR_SAVER_MONTH_8 */
    { "September", "September", "Septembre", "September", "Septiembre", "Settembre", "ספטמבר" },
    /* STR_SAVER_MONTH_9 */
    { "October", "Oktober", "Octobre", "Oktober", "Octubre", "Ottobre", "אוקטובר" },
    /* STR_SAVER_MONTH_10 */
    { "November", "November", "Novembre", "November", "Noviembre", "Novembre", "נובמבר" },
    /* STR_SAVER_MONTH_11 */
    { "December", "Dezember", "Decembre", "December", "Diciembre", "Dicembre", "דצמבר" },
};

/* Match the effective language: an English fallback must use English geometry too. */
bool remote_lang_is_rtl(void) {
    if (g_language != REMOTE_LANG_HE) return false;
#ifdef HARMONY_EXTERNAL_TEXT
    return fb_text_support_available();
#else
    return true;
#endif
}

const char *tr_lang(remote_str_id_t id, remote_lang_t lang) {
    if (id < 0 || id >= STR_COUNT) return "";
    if (lang < 0 || lang >= REMOTE_LANG_COUNT) lang = REMOTE_LANG_EN;
#ifdef HARMONY_EXTERNAL_TEXT
    if (lang == REMOTE_LANG_HE && !fb_text_support_available()) lang = REMOTE_LANG_EN;
#endif
    const char *s = g_remote_strings[id][lang];
    if (!s || !s[0]) s = g_remote_strings[id][REMOTE_LANG_EN];
    return s ? s : "";
}

const char *tr(remote_str_id_t id) {
    return tr_lang(id, g_language);
}

const char *remote_lang_code(remote_lang_t lang) {
    switch (lang) {
        case REMOTE_LANG_DE: return "de";
        case REMOTE_LANG_FR: return "fr";
        case REMOTE_LANG_NL: return "nl";
        case REMOTE_LANG_ES: return "es";
        case REMOTE_LANG_IT: return "it";
        case REMOTE_LANG_HE: return "he";
        case REMOTE_LANG_EN:
        default:            return "en";
    }
}

const char *remote_lang_name(remote_lang_t lang) {
    switch (lang) {
        case REMOTE_LANG_DE: return "Deutsch";
        case REMOTE_LANG_FR: return "Francais";
        case REMOTE_LANG_NL: return "Nederlands";
        case REMOTE_LANG_ES: return "Espanol";
        case REMOTE_LANG_IT: return "Italiano";
        case REMOTE_LANG_HE:
#ifdef HARMONY_EXTERNAL_TEXT
            if (!fb_text_support_available()) return "Hebrew (USB)";
#endif
            return "עברית";
        case REMOTE_LANG_EN:
        default:            return "English";
    }
}

remote_lang_t remote_lang_from_code(const char *code) {
    if (!code) return REMOTE_LANG_EN;
    if (strcmp(code,"he")==0 || strcmp(code,"HE")==0 || strcmp(code,"6")==0) return REMOTE_LANG_HE;
    if (strcmp(code, "de") == 0 || strcmp(code, "DE") == 0 || strcmp(code, "1") == 0) return REMOTE_LANG_DE;
    if (strcmp(code, "fr") == 0 || strcmp(code, "FR") == 0 || strcmp(code, "2") == 0) return REMOTE_LANG_FR;
    if (strcmp(code, "nl") == 0 || strcmp(code, "NL") == 0 || strcmp(code, "3") == 0) return REMOTE_LANG_NL;
    if (strcmp(code, "es") == 0 || strcmp(code, "ES") == 0 || strcmp(code, "4") == 0) return REMOTE_LANG_ES;
    if (strcmp(code, "it") == 0 || strcmp(code, "IT") == 0 || strcmp(code, "5") == 0) return REMOTE_LANG_IT;
    return REMOTE_LANG_EN;
}

void remote_lang_cycle(void) {
    g_language = (remote_lang_t)((g_language + 1) % REMOTE_LANG_COUNT);
}

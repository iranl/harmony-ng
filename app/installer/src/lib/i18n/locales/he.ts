// Machine-assisted Hebrew; tracked for human review in machine-translated.json.
import type { InstallerCatalog } from './en';

const he = {
  start: {
    title: 'מה ברצונך להתקין?',
    intro:
      'Harmony-NG מחליף את התוכנה של Logitech Harmony Hub ושל שלטי המסך שלו. הקבצים המקוריים נשמרים ונבדקים לפני התקנת Harmony-NG.',
    need_link: 'כבל נתונים USB, או Hub באותה רשת כמו מחשב זה',
    need_wifi: 'השם והסיסמה של רשת Wi-Fi ה-Hub צריכים להצטרף',
    need_power: 'ה-Hub מחובר לחשמל עבור כל ההתקנה',
    python: 'Python {version} במחשב הזה',
    script: 'מתקין: {path}',
    script_missing:
      'install_hub.py לא נמצא ליד אפליקציה זו. בחר אותו בתיקיית הכלים של מהדורת Harmony-NG.',
    choose_script: 'בחר install_hub.py',
    picked: 'קובץ זה פועל כתוכנית במחשב זה: בחר אותו רק מתוך מהדורת Harmony-NG.',
    python_missing:
      'יש צורך ב-Python 3.13 ומעלה ולא נמצא. התקן אותו מ-python.org, ואז פתח את האפליקציה הזו שוב.',
    python_too_old:
      'Python {version} ישן מדי. התקן את Python 3.13 ומעלה מ-python.org, ואז פתח את האפליקציה הזו שוב.',
    begin: 'התחל',
    fresh: 'Hub יד שנייה: התחל ללא מכשירים או תרחישים',
    fresh_hint:
      'משאיר את הגדרת Logitech של הבעלים הקודם מחוץ ל-Harmony-NG. בחר אותו לפני ההתקנה הראשונה: לא ניתן לבטל אותו מאפליקציה זו.',
    stopped: 'ההתקנה הופסקה.',
    network: 'רכזות ברשת שלך',
    searching: 'מחפש רכזות ברשת שלך...',
    none_found: 'אין תשובה ל-Hub ברשת שלך.',
    search_again: 'חפש שוב',
    address: 'ה־Hub לא ברשימה? כתובת ה־IP שלו',
    address_hint: 'עבור Hub ברשת אחרת או ב־VLAN שהחיפוש אינו מגיע אליו.',
    address_use: 'שימוש בכתובת זו',
    address_invalid: 'יש להזין כתובת IP כמו 192.168.1.20 או שם מארח.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'קושחה מקורית · {address}',
    hub_stock_version: 'קושחה מקורית {version} · {address}',
    update: 'עדכן דרך הרשת',
    update_hub: 'עדכן את {name} דרך הרשת',
    install: 'התקן',
    install_hub: 'התקן את Harmony-NG על {name}',
    usb: 'A Hub על USB',
    remote: 'שלט',
    remote_hint:
      'A Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home או Touch, גם עבור Hub שהותקן לפני',
  },
  steps: {
    label: 'התקנת שלבים',
    detect: 'מצא את ה-Hub',
    wifi: 'Wi-Fi',
    root: 'פתח את ה-Hub',
    backup: 'גבה את הקושחה המקורית',
    deploy: 'התקן את Harmony-NG',
    kernel6: 'מערכת לינוקס 6.18',
    verify: 'בדוק את ה-Hub',
  },
  steps_remote: {
    detect: 'מצא את השלט',
    root: 'פתח את השלט',
    backup: 'גבה את הקבצים המקוריים',
    kernel6: 'מערכת לינוקס 6.18',
    deploy: 'התקן את הממשק המרוחק',
    verify: 'בדוק את השלט',
    network: 'רשת USB',
  },
  status: {
    waiting: 'מחכה',
    running: 'בתהליך',
    percent: '{percent}%',
    done: 'בוצע',
    skipped: 'דילג',
    failed: 'נכשל',
  },
  progress: {
    amount: '{done} מתוך {total}',
    stalled: 'אין נתונים במשך {time}',
    left: 'נותרו כ־{time}',
    left_soon: 'נותרה פחות מדקה',
    waited: 'חלפו {elapsed} מתוך {limit} לכל היותר',
  },
  run: {
    title: 'התקנת Harmony-NG',
    writing: 'ה-Hub נכתב: השאר אותו מחובר לחשמל.',
    stopping: 'עוצרים. לשלב הריצה ניתן עד דקה להתנקות; כתיבת מערכת Linux 6.18 לעולם אינה קצרה.',
    stopping_quit:
      'מפסיק, ואז האפליקציה נסגרת. לשלב הריצה ניתן עד דקה להתנקות; כתיבת מערכת Linux 6.18 לעולם אינה קצרה.',
    stopping_kill:
      'עוצרים. ב-Windows שלב הריצה מסתיים בבת אחת, ללא ניקוי; כתיבת מערכת Linux 6.18 לעולם אינה קצרה.',
    stopping_quit_kill:
      'מפסיק, ואז האפליקציה נסגרת. ב-Windows שלב הריצה מסתיים בבת אחת, ללא ניקוי; כתיבת מערכת Linux 6.18 לעולם אינה קצרה.',
    writing_remote: 'השלט נכתב: שמור אותו על כבל ה-USB שלו.',
    uncut:
      'מערכת Linux 6.18 נכתבת כעת. יש להשאיר את ה־Hub מחובר עד לסיום השלב. אי אפשר להפסיק שלב זה.',
    uncut_remote:
      'מערכת Linux 6.18 נכתבת כעת. יש להשאיר את השלט מחובר בכבל USB עד לסיום השלב. אי אפשר להפסיק שלב זה.',
    stopping_uncut: 'ההתקנה תיעצר בסיום כתיבת Linux 6.18. יש להשאיר את המכשיר מחובר עד אז.',
  },
  prompt: { submit: 'המשך', yes: 'כן', no: 'לא', choose: 'בחר אפשרות.' },
  stop: {
    title: 'לעצור את ההתקנה?',
    message:
      'ה-Hub נכתב. עצירה עכשיו יכולה להשאיר אותו חצי מותקן: התחל שוב כדי לסיים. הגיבוי של הקושחה המקורית נשמר.',
    message_kill:
      'ה-Hub נכתב. ב-Windows, עצירה מסיימת את שלב הריצה בבת אחת, מבלי לנקות: ניתן להשאיר את ה-Hub מותקן למחצה, כאשר Harmony-NG אינו פועל, עד שתתחיל מחדש. כתיבת מערכת Linux 6.18 לעולם אינה קצרה. הגיבוי של הקושחה המקורית נשמר.',
    confirm: 'עצור',
    keep: 'המשך להתקין',
    message_remote:
      'השלט נכתב. עצירה עכשיו יכולה להשאיר אותו חצי מותקן: התחל שוב כדי לסיים. הגיבוי של הקבצים המקוריים שלו נשמר.',
    message_kill_remote:
      'השלט נכתב. ב-Windows, עצירה מסיימת את שלב הריצה בבת אחת, מבלי לנקות: ניתן להשאיר את השלט מותקן למחצה עד שתתחיל מחדש. כתיבת מערכת Linux 6.18 לעולם אינה קצרה. הגיבוי של הקבצים המקוריים שלו נשמר.',
    message_uncut:
      'הפסקת כתיבת Linux 6.18 עלולה למנוע את הפעלת ה־Hub. ההתקנה תיעצר בסיום הכתיבה בעוד כמה דקות. יש להשאיר את ה־Hub מחובר עד אז.',
    message_uncut_remote:
      'הפסקת כתיבת Linux 6.18 עלולה למנוע את הפעלת השלט. ההתקנה תיעצר בסיום הכתיבה בעוד כמה דקות. יש להשאיר את השלט מחובר בכבל USB עד אז.',
    confirm_uncut: 'עצירה בסיום השלב',
  },
  done: {
    title: 'Harmony-NG הותקן',
    address: 'כתובת Hub',
    open_web_ui: 'פתח את ממשק המשתמש של האינטרנט',
    backup: 'גיבוי של הקושחה המקורית',
    backup_hint: 'שמור את זה: זה מחזיר את הקושחה המקורית ל-Hub.',
    remote_hint: 'Harmony-NG פועל גם בשלטי מסך Harmony: התקן אחד כעת, או מאוחר יותר ממסך ההתחלה.',
    remote_title: 'שלט מוכן',
    remote_backup: 'גיבוי של הקבצים המקוריים של השלט',
    remote_backup_hint: 'שמור את זה: זה מחזיר את הקבצים המקוריים לשלט.',
    another: 'שלט נוסף',
    another_hint: 'שלט נוסף: נתק את זה, חבר את הבא, ואז התקן אותו.',
    remote_ui: 'ממשק מרוחק (remote_ui)',
    paired: 'בשילוב עם Hub',
    unpaired: 'עדיין לא משויך ל-Hub',
    unpaired_hint:
      'בשלט, פתח את הגדרות > מערכת > התאמה וקישור RF > התחל צימוד ל-Hub, ולאחר מכן לחץ על התאמה באפליקציית האינטרנט של ה-Hub (הגדרות > שלטים) תוך 30 שניות.',
    finish: 'סיים',
  },
  remote: {
    open: 'התקן שלט',
    title: 'חבר את השלט',
    intro:
      'עבור Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home ו-Touch. ברגע שהוא מחובר לחשמל, ההתקנה מפעילה את שלביה בזה אחר זה בחלון זה.',
    before: 'לפני שמתחילים',
    unplug_hub: 'נתק את כבל ה-USB של ה-Hub מהמחשב הזה',
    plug_remote: 'חבר את השלט באמצעות כבל נתונים USB, ביציאה התחתונה שלו (לא עריסת הטעינה)',
    steps: 'שלבים',
    root_hint:
      'שלט עם הקושחה המקורית שלו, פעם אחת: נותן למחשב זה גישה אליו ושומר את הקבצים המקוריים שלו.',
    kernel6_hint:
      'המערכת שעליה פועל ממשק Harmony-NG: כ-20 דקות בפעם הראשונה, עם הגיבוי; מתעדכן בכל מהדורה חדשה.',
    deploy_hint: 'הממשק של השלט, מתעדכן בכל מהדורה חדשה.',
    next_remote:
      'שלט נוסף: נתק את זה, חבר את הבא והתחל מחדש. עם כל מהדורה חדשה של Harmony-NG, התקן כל שלט מחדש: מדלגים על השלבים שכבר יש לו.',
    no_answer:
      'ייתכן ששלט שהוגדר עם מהדורה ישנה יותר לא יענה לאחר חיבורו: הפעל אותו מחדש עם כבל USB מחובר, ואז התחל מחדש.',
    guide: 'מדריך מרחוק',
    start: 'התקן בשלט הזה',
    stopped: 'התקנת השלט הופסקה.',
  },
  failed: {
    title: 'ההתקנה נעצרה',
    step: 'בשלב {step}',
    retry_hint: 'נסה שוב מפעיל את ההתקנה שוב.',
    invalid_line: 'המתקין שלח שורה שהאפליקציה הזו לא יכולה לקרוא.',
    unsupported_version:
      'מתקין זה חדש יותר מהאפליקציה הזו. השתמש באפליקציה מאותה מהדורה של Harmony-NG.',
    no_result: 'המתקין נעצר מבלי לומר כיצד הסתיימה ההתקנה.',
  },
  hub: {
    address: 'כתובת Hub להרצה הבאה: {address}',
    resume: 'אם ה-Hub עונה בכתובת זו, השלבים שכבר יש לו מדלגים.',
    forget: 'תשכח מהכתובת הזו',
  },
  log: {
    title: 'יומן ניפוי באגים',
    filter: 'הצג',
    filter_debug: 'ניפוי באגים',
    filter_info: 'מידע',
    filter_warn: 'אזהרות',
    filter_error: 'שגיאות',
    level_debug: 'ניפוי באגים',
    level_info: 'מידע',
    level_warn: 'אזהרה',
    level_error: 'שגיאה',
    copy: 'העתק',
    copied: 'השורות הועתקו',
    copy_failed: 'לא ניתן היה להעתיק את השורות.',
    export: 'יומן ייצוא',
    file: 'harmony-ng-install.log',
    saved: 'היומן נשמר ב-{path}',
    save_failed: 'לא ניתן היה לשמור את היומן: {error}',
    empty: 'עדיין אין שורות.',
    shown: 'ערכים המוצגים: {shown} או {total}',
  },
  errors: {
    python_missing: 'Python 3.13 ואילך לא נמצא.',
    python_too_old: 'Python {version} ישן מדי: המתקין צריך גרסה 3.13 ומעלה.',
    script_missing: '{path} לא נמצא.',
    busy: 'התקנה כבר פועלת.',
    spawn: 'תוכנית ההתקנה לא הצליחה להפעיל: {detail}',
    unknown: 'משהו השתבש: {detail}',
  },
  script: {
    detect: {
      looking: 'מחפש את ה-Hub',
      ssh_system: 'ה-Hub ב-{ip} עונה על SSH (מערכת לינוקס 6.18)',
      ssh_ng3: 'ה-Hub ב-{ip} עונה על SSH (הגרעין המקורי, Harmony-NG 3.x)',
      ssh_rooted: 'ה-Hub ב-{ip} עונה על SSH (קושחה מקורית, כבר פתוחה)',
      lan: 'Hub ברשת ב-{ip} (עדיין לא פתוח)',
      usb: 'Hub על USB',
      usb_ng: 'Hub על USB עם Harmony-NG; root עדיין לא נכנס דרך SSH ב-{ip}',
      searching: 'מחפש רכזות ברשת',
      remote_looking: 'מחפש את השלט ב-USB',
      remote_ssh_stock: 'השלט עונה על SSH (הליבה המקורית, כבר פתוחה)',
      remote_ssh_system: 'השלט עונה על SSH (מערכת לינוקס 6.18)',
      remote_hid: '{model} על USB, קושחה מקורית {version}',
      remote_http: 'שלט ברשת ה-USB שלו עם הקושחה המקורית (עדיין לא פתוחה)',
      remote_network: 'שלט ב-USB; רשת ה-USB שלה עדיין לא עונה',
    },
    network: {
      remote_after_root: 'רשת ה-USB של השלט עולה ברגע שהיא נפתחת',
      remote_up: 'השלט עונה ב-{ip}',
      remote_waiting: 'ממתין לרשת USB של השלט',
      remote_driver: 'Windows זקוק למנהל התקן הרשת USB של השלט',
      remote_address: 'הקצאת כתובת למתאם רשת ה־USB של השלט (Windows יבקש הרשאות מנהל)',
    },
    wifi: {
      rooted: 'ה-Hub כבר פתוח',
      on_network: 'ה-Hub כבר נמצא ברשת',
      harmony_ng: 'Harmony-NG כבר פועל על ה-Hub',
      settings: 'הגדרות Wi-Fi',
      kept: 'ה-Hub שומר על ה-Wi-Fi שלו (השלב הבא בודק שהוא מחובר)',
      set: 'השלב הבא שולח את ההגדרות עבור "{ssid}" על פני USB',
    },
    root: {
      ssh_works: 'גישת שורש מעל SSH כבר עובדת',
      rooting: 'פתיחת ה-Hub (גישה ל-SSH, גיבוי של הקושחה המקורית)',
      usb_key: 'התקנת מפתח SSH על פני USB',
      done: 'גישת שורש דרך SSH עובדת ב-{ip}',
      remote_rooting: 'פתיחת השלט (גישה SSH, גיבוי של הקבצים המקוריים שלו)',
    },
    backup: {
      ng3: 'ה-Hub כבר לא מריץ את הקושחה המקורית: Harmony-NG מותקן',
      system: 'ה-Hub כבר לא מריץ את הקושחה המקורית: הוא מריץ את מערכת Linux 6.18',
      earlier: 'צולם לפני: {path}',
      saving: 'גיבוי /cache ו-/data',
      saved: 'נשמר ונבדק: {path}',
      remote_system: 'השלט כבר מריץ את מערכת Linux 6.18',
      remote_saving: 'גיבוי של /data, /opt/luadraws ו-/etc של השלט',
    },
    kernel6: {
      kept: 'ה-Hub שומר על מערכת Linux 6.18 שלו',
      moved: 'ה־Hub מריץ Linux 6.18 ועבר מ־{old} ל־{new}',
      switching: 'מעבר למערכת Linux 6.18',
      updating: 'עדכון מערכת Linux 6.18',
      unchanged: 'ל-Hub כבר יש את הליבה ואת מערכת הקבצים הבסיסית הזו',
      done: 'ה-Hub מריץ את מערכת לינוקס 6.18',
      remote_kept: 'השלט שומר על מערכת Linux 6.18 שלו',
      remote_preparing: 'התקנה של מה שהמתג צריך על הקרנל המקורי',
      remote_done: 'השלט מריץ את מערכת Linux 6.18',
      remote_unchanged: 'הליבה ומערכת קובצי השורש האלה כבר מותקנות בשלט',
    },
    deploy: { deploying: 'התקנת Harmony-NG', done: 'Harmony-NG מותקן' },
    verify: {
      checking: 'בדיקת השירותים וממשק המשתמש באינטרנט',
      moved: 'לאחר ההתקנה ה־Hub עבר מ־{old} ל־{new}',
      done: 'השירותים פועלים וממשק המשתמש של האינטרנט עונה',
      plugins: 'עדכון תוספים למערכת זו ({count})',
      done_plugins:
        'השירותים פועלים וממשק האינטרנט מגיב. יש לעדכן את התוספים הבאים בהגדרות תחת תוספים – {names}',
      done_plugins_unchecked:
        'השירותים פועלים וממשק האינטרנט מגיב. בדיקת התוספים נכשלה. יש לבדוק בהגדרות תחת תוספים.',
      remote_checking: 'בודקים שהממשק של השלט פועל',
      remote_paired: 'ממשק השלט {version} פועל; השלט משויך ל-Hub',
      remote_unpaired: 'ממשק השלט {version} פועל; השלט עדיין לא משויך ל-Hub',
    },
    prompt: {
      host_key:
        'מפתח המארח SSH של {ip} השתנה (Hub נפתח שוב, אופס או הוחלף?). לשכוח את המפתח הישן ולסמוך על החדש?',
      hub_ip: 'כתובת ה-IP של ה-Hub ברשת שלך',
      method: 'איך ה-Hub מחובר?',
      method_usb: 'כבל USB (Harmony Hub)',
      method_lan: 'רשת בלבד (Harmony Pro 2400, או Hub ש-USB לא רואה)',
      wifi_setup: 'האם להגדיר את ה-Wi-Fi של ה-Hub עכשיו? (לא: זה כבר נמצא ברשת 2.4 גיגה-הרץ שלך)',
      wifi_ssid: 'שם רשת Wi-Fi (2.4 GHz)',
      wifi_ssid_empty: 'שם הרשת לא יכול להיות ריק. שם רשת Wi-Fi (2.4 GHz)',
      wifi_password: 'סיסמת Wi-Fi עבור "{ssid}"',
      root_wifi_ssid: 'שם רשת Wi-Fi (2.4 GHz)',
      root_wifi_password: 'סיסמת Wi-Fi עבור "{ssid}"',
      battery:
        'האם ה-Hub מופעל ממקור מגובה סוללה (בנק כוח, מחשב נייד)? הפסקת חשמל בזמן שהגרעין נכתב יכול לעצב אותו.',
      battery_stock:
        'האם ה-Hub מופעל ממקור מגובה בסוללה (בנק כוח, מחשב נייד)? הפסקת חשמל בזמן שהגרעין נכתב יכול לעצב אותו. הכל ב-/cache הולך (מערכת Linux 6.18 מייצרת מערכת חדשה; לאחר מכן ההתקנה מחזירה את הקבצים של Harmony-NG).',
      battery_old_layout:
        'האם ה-Hub מופעל ממקור מגובה בסוללה (בנק כוח, מחשב נייד)? הפסקת חשמל בזמן שהגרעין נכתב יכול לעצב אותו. הכל ב-/cache מלבד דגלי האתחול הולך (ההתקנה מחזירה את הקבצים של Harmony-NG).',
      firmware_update:
        'הקושחה אינה העדכנית ביותר. להוריד ולהתקין תחילה את הקושחה הרשמית העדכנית ביותר ({version})?',
      icons:
        '{file} לא נמצא. לבנות אותו עכשיו (בערך 1,350 אייקוני מכשירים ותרחישים, מגיבוי מרוחק במחשב זה כאשר יש כזה, אחרת מהקושחה המרוחקת של Logitech)?',
      fallback_wifi_ssid:
        'שם רשת Wi-Fi Fallback (השאירו אותו ריק כדי לדלג עליו, עבור Ethernet בלבד)',
      fallback_wifi_password: 'סיסמת Fallback Wi-Fi (ריקה עבור רשת פתוחה)',
      method_update: 'עדכן {name} ב-{address} דרך הרשת (Harmony-NG)',
      method_install: 'התקן ב-{name} ב-{address} (קושחה מקורית)',
      remote_driver: 'להתקין את מנהל ההתקן של הרשת USB עבור השלט כעת? Windows מבקש זכויות מנהל.',
      remote_switch:
        'השלט מופעל מחדש במערכת Linux 6.18. שמור אותו טעון ועל כבל ה-USB שלו עד שהוא חוזר (כ-20 דקות עם הגיבוי שלו). לְהַמשִׁיך?',
    },
    error: {
      host_key_changed: 'מפתח המארח SSH של {ip} השתנה.',
      unknown_kernel: '{ip} מריץ את הקרנל {release}: לא Harmony Hub.',
      no_address: 'לא ניתנה כתובת Hub.',
      root_failed: 'פתיחת ה-Hub הופסקה (סטטוס יציאה {status}); ראה את יומן ניפוי הבאגים.',
      no_ssh: 'ה-Hub נפתח, אבל ה-root לא מתחבר מעל SSH ב-{ip}.',
      no_ssh_usb_key: 'מפתח SSH הותקן מעל USB, אך שורש אינו מתחבר מעל SSH ב-{ip}.',
      usb_network:
        'ה-Hub ב-USB מריץ את Harmony-NG, אבל SSH לא עונה לא ברשת ה-USB שלה ({ip}) ולא מעל Wi-Fi.',
      ssh_key: 'אין מפתח SSH להתקנה מעל USB: {error}',
      usb_key_failed:
        'ה-Hub לא לקח מפתח SSH על פני USB (מצב יציאה {status}); ראה את יומן ניפוי הבאגים.',
      backup_failed: 'אין גיבוי מסומן של הקושחה המקורית: לא נכתב יותר ל-Hub.',
      kernel6_required: 'Harmony-NG זה זקוק למערכת Linux 6.18; ה-Hub מריץ את הליבה המקורית.',
      kernel6_failed:
        'כתיבת מערכת Linux 6.18 הופסקה (סטטוס יציאה {status}); ראה את יומן ניפוי הבאגים.',
      deploy_missing: 'deploy_hub.py לא נמצא ליד תוכנית ההתקנה.',
      deploy_failed: 'התקנת Harmony-NG הופסקה (מצב יציאה {status}); ראה את יומן ניפוי הבאגים.',
      verify_ssh: 'SSH עד {ip} נכשלו: לא ניתן היה לבדוק את השירותים.',
      verify_daemon: 'hub_daemon לא פועל ב-Hub.',
      verify_web: 'ממשק המשתמש של האינטרנט אינו עונה על {ip}:{port}.',
      internal: 'שגיאה בלתי צפויה: {error}',
      no_ssh_client: 'לקוח OpenSSH לא נמצא ({missing}).',
      known_hosts: 'לא ניתן להשתמש בקובץ ה-known_hosts של SSH: {problem}',
      cancelled: 'בוטל: לא נעשה יותר.',
      cancelled_stop: 'בוטל: {stop}.',
      interrupted: 'נקטע.',
      interrupted_stop: 'מופרע: {stop}.',
      interrupted_step: 'נקטע',
      ng_no_ssh: '{name} ב-{ip} מריץ את Harmony-NG, אבל ה-root לא מתחבר דרך SSH מהמחשב הזה.',
      remote_unknown_kernel: 'המכשיר ב-{ip} מריץ את הקרנל {release}: לא שלט הרמוני.',
      remote_tool_missing: '{tool} לא נמצא ליד המתקין.',
      remote_driver: 'לרשת USB של השלט אין דרייבר במחשב זה.',
      remote_no_ssh: 'השלט עונה ב-SSH, אבל ה-root לא מתחבר עם המפתח של המחשב הזה.',
      remote_address: 'למתאם רשת ה־USB של השלט אין כתובת ברשת השלט.',
      remote_ssh_silent: 'השלט זמין ב־{ip}, אבל שירות SSH אינו מגיב.',
      remote_no_answer: 'רשת ה-USB של השלט נמצאת שם, אך השלט אינו עונה ב-{ip}.',
      remote_usb_access: '{details}',
      remote_none: 'לא נמצא שלט ב-USB.',
      remote_root_failed: 'פתיחת השלט נעצרה (מצב יציאה {status}); ראה את יומן ניפוי הבאגים.',
      remote_no_ssh_after_root: 'השלט נפתח, אבל ה-root לא מתחבר דרך SSH ב-{ip}.',
      remote_backup_failed: 'אין גיבוי מסומן של השלט: לא נכתב לו יותר.',
      remote_kernel6_required: 'Harmony-NG זה זקוק למערכת Linux 6.18; השלט מריץ את הליבה המקורית.',
      remote_deploy_failed:
        'התקנת Harmony-NG על השלט הופסקה (מצב יציאה {status}); ראה את יומן ניפוי הבאגים.',
      remote_kernel6_failed:
        'כתיבת מערכת Linux 6.18 לשלט הופסקה (סטטוס יציאה {status}); ראה את יומן ניפוי הבאגים.',
      remote_verify_ssh: 'SSH לשלט נכשל: לא ניתן היה לבדוק את הממשק שלו.',
      remote_verify_ui: 'הממשק של השלט (remote_ui) אינו פועל.',
      remote_verify_version: 'הממשק של השלט אינו זה של המהדורה הזו.',
      remote_hub_on_usb: 'Harmony Hub נמצא ב-USB, לא בשלט.',
    },
    hint: {
      host_key_changed: 'בדוק ש-{ip} הוא ה-Hub שלך, ואז הפעל שוב את ההתקנה וקבל את המפתח החדש.',
      check_address: 'בדוק את הכתובת של ה-Hub.',
      enter_address: 'הזן את הכתובת של ה-Hub.',
      root_failed: 'תקן את הסיבה לשמות יומן ניפוי הבאגים, ולאחר מכן הפעל את ההתקנה שוב.',
      no_ssh: 'בדוק ש-{ip} היא הכתובת של ה-Hub, ואז הפעל שוב את ההתקנה.',
      usb_network:
        'נתק את הכבל USB, חבר אותו שוב והמתן דקה: מחשב זה חייב להגדיר מתאם רשת עבור Hub (כתובת 192.168.7.2). לאחר מכן הפעל שוב את ההתקנה.',
      ssh_key: 'תקן את המפתח ששמו, ואז הפעל את ההתקנה שוב.',
      usb_key_failed:
        'כאשר יומן ניפוי הבאגים אומר של-Hub כבר יש מפתח, או שה-Hub מריץ את Harmony-NG 3.x (שאינו לוקח מפתח על פני USB), העתק את המפתח איתו נפתח Hub (קבצי ה-harmony_owner_ בתיקייה .ssh של המחשב הזה, התקינו את התיקיה הזו של המחשב הזה, ולאחר מכן התקינו את התיקיה הזו של המחשב. שוב.',
      backup_failed: 'תקן את הסיבה לשמות יומן ניפוי הבאגים, ולאחר מכן הפעל את ההתקנה שוב.',
      kernel6_required: 'הפעל את ההתקנה שוב עם מערכת Linux 6.18.',
      deploy_missing: 'השתמש במתקין של חבילת מהדורה מלאה.',
      verify_ssh: 'המתן עד שה-Hub יחזור, ואז פתח את ממשק המשתמש באינטרנט בדפדפן.',
      verify_daemon: 'בדוק את /tmp/harmony-init.log ב-Hub.',
      verify_web: 'המתן דקה ופתח אותו בדפדפן; בדוק את /tmp/harmony-init.log ב-Hub.',
      kernel_write:
        'קרא את השורות האחרונות של יומן ניפוי הבאגים: כשהם אומרים שכתיבת הקרנל נכשלה, אל תפעיל מחדש את ה-Hub ותפעיל את ההתקנה שוב בבת אחת.',
      resume: 'הפעל את ההתקנה שוב: הוא בודק את ה-Hub ומדלג על השלבים שכבר בוצעו.',
      run_again: 'הפעל שוב את ההתקנה.',
      no_ssh_client:
        'התקן את לקוח OpenSSH (Windows: הגדרות > תכונות אופציונליות > לקוח OpenSSH), ואז הפעל את ההתקנה שוב.',
      known_hosts: 'תקן את הבעלים של הקובץ שהוא שם.',
      ng_no_ssh:
        'הפעל את ההתקנה במחשב שהתקין את Harmony-NG על ה-Hub הזה: יש לו את המפתח SSH של Hub. אם ה-Hub זה עתה הופעל מחדש, המתן דקה ונסה שוב.',
      remote_kernel_write:
        'קרא את השורות האחרונות של יומן ניפוי הבאגים: כשהם אומרים שכתיבת הקרנל נכשלה, אל תפעיל מחדש את השלט ותפעיל את ההתקנה שוב בבת אחת.',
      remote_resume: 'הפעל את ההתקנה שוב: הוא בודק את השלט ומדלג על השלבים שכבר בוצעו.',
      remote_driver: 'התקן את מנהל ההתקן (Windows מבקש זכויות מנהל), ולאחר מכן הפעל את ההתקנה שוב.',
      remote_no_ssh: 'הפעל את ההתקנה במחשב שפתח את השלט הזה: יש לו את מפתח ה-SSH של השלט.',
      remote_address_windows:
        'יש להפעיל שוב את ההתקנה ולאשר את השינוי כש־Windows מבקש הרשאות מנהל. רק מתאם זה יקבל כתובת.',
      remote_address_command: 'יש להקצות כתובת במסוף באמצעות {command} ולהפעיל שוב את ההתקנה.',
      remote_ssh_silent:
        'יש להפעיל מחדש את השלט כשכבל ה־USB מחובר ואז לחזור על ההתקנה. בליבה המקורית SSH דרך USB מופעל רק כשהכבל מחובר בעת האתחול.',
      remote_no_answer:
        'הפעל מחדש את השלט עם כבל USB מחובר (שלט שהוגדר עם מהדורה ישנה יותר עשוי לתת למחשב זה שום כתובת עד אז), ואז הפעל את ההתקנה שוב.',
      remote_no_answer_windows:
        'הפעל מחדש את השלט עם הכבל USB מחובר (שלט רחוק שהוגדר עם מהדורה ישנה יותר עשוי לתת למחשב זה שום כתובת עד אז), ואז הפעל את ההתקנה שוב. אם הוא עדיין לא עונה, התקן שוב את מנהל ההתקן של הרשת USB של השלט (tools/setup_remote_driver.ps1, כמנהל): הוא נותן למתאם כתובת.',
      remote_usb_access:
        'תן למחשב זה גישה לשלט (ב-Linux, כלל udev של המדריך המרוחק), ואז הפעל שוב את ההתקנה.',
      remote_plug:
        'חבר את השלט עם כבל נתונים USB ביציאה התחתונה שלו (לא עריסת הטעינה), הפעל אותו ואז הפעל שוב את ההתקנה.',
      remote_restart: 'הפעל מחדש את השלט עם כבל USB מחובר, ואז הפעל שוב את ההתקנה.',
      remote_hub_on_usb:
        'נתק את כבל ה-USB של ה-Hub, חבר את השלט עם כבל נתונים USB ביציאה התחתונה שלו, ואז הפעל שוב את ההתקנה.',
    },
    stop: {
      killed: '{tool} הסתיים באמצע הצעד שלו',
      killed_restarted: '{tool} הסתיים באמצע צעדו; השירותים של Hub הופעלו שוב',
      killed_not_restarted:
        '{tool} הסתיים באמצע צעדו; לא ניתן היה להפעיל שוב את השירותים של Hub: הפעל /data/harmony/init.sh start ב-{ip}',
      ended: '{tool} נעצר באמצע הצעד שלו וסיים אותו',
      timeout: '{tool} לא סיים את השלב שלו בתוך {seconds} s והסתיים: ה-Hub עשוי להיות מותקן למחצה',
      killed_half: '{tool} הסתיים באמצע הצעד שלו: ה-Hub עשוי להיות מותקן למחצה',
      remote_timeout:
        '{tool} לא סיים את השלב שלו בתוך {seconds} s והסתיים: השלט עשוי להיות מותקן למחצה',
      remote_killed_half: '{tool} הסתיים באמצע השלב שלו: השלט עשוי להיות מותקן למחצה',
      uncut: 'אין לנתק את המכשיר. בקשת עצירה תמתין לסיום השלב שאי אפשר להפסיק.',
      uncut_ended: 'השלב שאי אפשר להפסיק הסתיים',
    },
  },
} satisfies InstallerCatalog;

export default he;

#ifndef WIFI_CONFIG_H
#define WIFI_CONFIG_H

/*
 * The Hub's Wi-Fi network (wpa_supplicant), shared by every writer: the web UI and API in
 * hub_daemon (POST /api/wifi-test, /api/wifi-save) and the USB setup in hub_util (usbwifi).
 *
 * - wifi_config_text(): the configuration file for one network, values written as typed
 *   (wpa_conf.h has the rules and refuses what the format cannot carry);
 * - wifi_config_test(): writes the candidate to both files, asks wpa_supplicant to use it (and
 *   starts wpa_supplicant on ath0 when it does not run, as network_manager.sh does) and waits
 *   up to 12 s for the link; on failure each file gets its previous content back, or is
 *   removed when it did not exist, and wpa_supplicant is pointed back at it, so the Hub stays
 *   on its old network (or on none, as before); on success the previous network stays in both
 *   files as a fallback of lower priority (wifi_config_merge());
 * - while a test runs, copies of the previous files and a mark listing them are on flash next
 *   to the files: a test cut short (the process killed, the power cut) is undone by
 *   wifi_config_recover(), called when hub_daemon and the USB setup start and before every
 *   new test;
 * - wifi_config_save(): writes both files (both or neither), the networks already in them kept
 *   as fallbacks, and, with apply, reconfigures.
 *
 * One test or apply at a time across processes: a lock file in /tmp with the holder's pid (a
 * pthread mutex cannot be shared with another program; a second caller is refused at once:
 * a test takes seconds and its caller is waiting on an HTTP request).
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_CONF_PATH "/etc/wpa_supplicant.conf"
#define WIFI_CONF_ATH0_PATH "/etc/wpa_supplicant.ath0.conf"
#define WIFI_CLI_PATH "/usr/sbin/wpa_cli"
#define WIFI_LOCK_PATH "/tmp/harmony_wifi_test.lock"
#define WIFI_SUPPLICANT_PATH "/usr/sbin/wpa_supplicant"
#define WIFI_WLANCONFIG_PATH "/sbin/wlanconfig"
#define WIFI_IFCONFIG_PATH "/sbin/ifconfig"
/* the previous files while a test runs; the mark ("conf=0|1 ath0=0|1": which files existed) is
 * written after both copies and removed first when the test ends */
#define WIFI_BACKUP_CONF_PATH "/etc/wpa_supplicant.conf.pretest"
#define WIFI_BACKUP_ATH0_PATH "/etc/wpa_supplicant.ath0.conf.pretest"
#define WIFI_TEST_MARK_PATH "/etc/wpa_supplicant.pretest"

/* present (build/build_rootfs6.sh): the system's wpa_supplicant has SAE (WPA3-Personal). An
 * older one rejects a file with key_mgmt=SAE altogether, so SAE is written only with it. */
#define WIFI_SAE_MARK_PATH "/usr/lib/kernel6/wpa_supplicant.sae"

/* present (build/kernel6/rc.sh): ath0 is a USB Wi-Fi adapter (it may have 5 GHz); without it
 * ath0 is the Hub's own radio, 2.4 GHz only */
#define WIFI_ADAPTER_MARK_PATH "/tmp/harmony_wifi_adapter"

/* Band tags (id_str) of the networks in the file: the band each network was joined on */
#define WIFI_BAND_24 1
#define WIFI_BAND_5 2
#define WIFI_BAND_TAG_24 "hng-2g"
#define WIFI_BAND_TAG_5 "hng-5g"
#define WIFI_TEXT_MAX 4096

/* 1 when the system's wpa_supplicant has SAE (WIFI_SAE_MARK_PATH) */
int wifi_config_has_sae(void);

/* 0, or -1 when buf is too small */
int wifi_config_text(char *buf, size_t len, const char *ssid, const char *psk, int is_open, int hidden);

/* The file for new_text's one network (highest priority, tagged with band: WIFI_BAND_24,
 * WIFI_BAND_5 or 0 = not known) followed by fallbacks from prev_text (may be NULL): the network
 * used before (in_use, as wpa_cli prints it, when it is stored there; else the one of highest
 * priority that is not the new one), and, when neither is tagged 2.4 GHz, the first 2.4 GHz
 * one, so the Hub's own radio always has a network to go back to. Never an open network. A
 * network without a tag counts as 2.4 GHz when no tagged one is there (it was stored before the
 * tags, by the built-in radio); with in_use_24 the network in use is the built-in radio's and is
 * tagged 2.4 GHz when it has no tag. 0, or -1 when out is too small or new_text has no network. */
int wifi_config_merge(char *out, size_t len, const char *new_text, const char *prev_text, int band,
                      const char *in_use, int in_use_24);

/* 0 when the Hub associated with the network; -1 with the reason in err otherwise (nothing
 * changed then). Refused at once when another test or apply runs. */
int wifi_config_test(const char *ssid, const char *psk, int is_open, int hidden, char *err, size_t err_len);
/* Same as wifi_config_test, with optional country ("": clear, "00": clear, "XX": set, NULL: keep stored). */
int wifi_config_test_country(const char *ssid, const char *psk, int is_open, int hidden, const char *country,
                             char *err, size_t err_len);

/* Writes both wpa_supplicant files (under the test lock); apply 1 = then "wpa_cli reconfigure"
 * in the background. 0, -1 (flash full: both files keep their old content) or WIFI_SAVE_BUSY
 * (a Wi-Fi test or forget runs: nothing written). */
#define WIFI_SAVE_BUSY -2
#define WIFI_COUNTRY_CONN_FAILED -3
int wifi_config_save(const char *ssid, const char *psk, int is_open, int hidden, int apply);
/* Same as wifi_config_save, with optional country ("": clear, "00": clear, "XX": set, NULL: keep stored). */
int wifi_config_save_country(const char *ssid, const char *psk, int is_open, int hidden, const char *country, int apply);

/* Test, then save, under one lock (the USB setup): 0 when the network works and was saved;
 * -1 with the reason in err, the previous configuration kept. */
int wifi_config_apply(const char *ssid, const char *psk, int is_open, int hidden, char *err, size_t err_len);

struct wifi_status {
    int completed;          /* wpa_state=COMPLETED */
    char wpa_state[32];
    char ssid[132];         /* as wpa_cli prints it: escaped like wpa_ssid_txt() (\", \\, \xHH) */
    char key_mgmt[32];
    char ip[32];            /* empty when ath0 has no address */
};

/* The live state from "wpa_cli -i ath0 status" (and ath0's address) */
void wifi_config_status(struct wifi_status *st);

#define WIFI_SSID_MAX 32

/* The stored key of the network named ssid in text (a wpa_supplicant file): the pass phrase as
 * typed (up to the last quote) or the 64 hex digit key. 0, or -1 when that network is not
 * there, is open or has no key (out is empty then). */
int wifi_config_psk_of(const char *text, const char *ssid, char *out, size_t len);

/* a name in wpa_cli's escaped form (wpa_ssid_txt()): 4 bytes per byte at most */
#define WIFI_SSID_TXT_MAX (4 * WIFI_SSID_MAX + 1)

/* The real name behind txt, a name as wpa_cli prints it (scan_results, status), to show or to put
 * in a request; txt itself when the name is not UTF-8 text without control bytes, as in
 * wifi_config_fallbacks(). out needs WIFI_SSID_TXT_MAX bytes. */
void wifi_config_ssid_name(const char *txt, char *out, size_t len);

/* The fallback networks stored after the Hub's own (the first by priority): their SSIDs in ssids,
 * best first, each as it is when it is UTF-8 text without control bytes, else in wpa_cli's
 * escaped form (so a JSON answer stays valid UTF-8; wifi_config_forget() takes either form);
 * returns how many (0 when no file) */
int wifi_config_fallbacks(char ssids[][WIFI_SSID_TXT_MAX], int max);

/* Removes a stored fallback network (named by its bytes, or as wifi_config_fallbacks() lists it)
 * from both files and from the running wpa_supplicant.
 * 0, or one of these with the reason in err: */
#define WIFI_FORGET_NOT_STORED -1 /* not in the file (or no SSID given) */
#define WIFI_FORGET_IN_USE -2     /* the Hub's own network, or the one it is connected to now */
#define WIFI_FORGET_BUSY -3       /* a Wi-Fi test or save runs */
#define WIFI_FORGET_WRITE -4      /* flash full: the files keep their content */
int wifi_config_forget(const char *ssid, char *err, size_t err_len);

/* Undoes a test that was cut short (see above): 1 when the previous files were put back, 0
 * when there was nothing to undo or a live test runs, -1 when the copies could not be read
 * (the mark is removed then, the files stay as they are). */
int wifi_config_recover(void);

/* The USB Wi-Fi setup switch in ethernet.conf (conf_path): 0 when it holds USB_WIFI_SETUP=0
 * (quotes and blanks allowed), 1 otherwise, also when the file or the key is missing (on by
 * default, as stock) */
int wifi_usb_setup_setting(const char *conf_path);

/* The USB Wi-Fi adapter switch in ethernet.conf: 1 only with USB_WIFI_ADAPTER=1 (off by
 * default). On, build/kernel6/rc.sh looks for a USB Wi-Fi adapter at boot and uses it. */
int wifi_usb_adapter_setting(const char *conf_path);

/* A path of the list above; test builds (TEST_HARNESS) put it under $HARMONY_WIFI_ROOT */
const char *wifi_config_path(const char *path, char *buf, size_t len);

/* 1 when cc is NULL/empty/"00" (world/default) or two uppercase ASCII letters (ISO 3166-1 alpha-2). */
int wifi_country_valid(const char *cc);

/* Reads the global country=XX setting from the stored wpa_supplicant.conf (empty when unset or "00").
 * 0 on success, -1 on invalid arguments. */
int wifi_config_get_country(char *out, size_t len);

/* Updates country=XX in both wpa_supplicant files (preserving networks). When apply is non-zero
 * and wpa_supplicant is running, applies it and verifies an active link stays connected (restoring
 * the previous files on failure and returning WIFI_COUNTRY_CONN_FAILED).
 * Returns 0, -1 (invalid or write error), WIFI_SAVE_BUSY, or WIFI_COUNTRY_CONN_FAILED. */
int wifi_config_set_country(const char *cc, int apply, char *err, size_t err_len);

#ifdef __cplusplus
}
#endif

#endif /* WIFI_CONFIG_H */

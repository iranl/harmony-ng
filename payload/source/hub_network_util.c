#include "hub_network_util.h"
#include "platform.h"
#include "http_util.h"
#include "config_store.h"
#include "wpa_conf.h"
#include "wifi_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <stdint.h>
#include <ifaddrs.h>

void net_get_local_ip(int sock_fd, char *buf, size_t max_len) {
    struct sockaddr_in sin;
    socklen_t len = sizeof(sin);
    /* inet_ntop into a local buffer: inet_ntoa formats into one static buffer, shared by the
     * request threads and the main loop (mDNS, SSDP) */
    char ip[INET_ADDRSTRLEN];
    if (getsockname(sock_fd, (struct sockaddr *)&sin, &len) == 0 &&
        inet_ntop(AF_INET, &sin.sin_addr, ip, sizeof(ip)) != NULL) {
        if (strcmp(ip, "0.0.0.0") != 0) {
            strncpy(buf, ip, max_len - 1);
            buf[max_len - 1] = '\0';
            return;
        }
    }
    strncpy(buf, "127.0.0.1", max_len - 1);
    buf[max_len - 1] = '\0';
}

void net_get_network_details(char *iface_out, size_t iface_len,
                             char *gw_out, size_t gw_len,
                             char *mask_out, size_t mask_len,
                             char *mac_out, size_t mac_len) {
    if (iface_out && iface_len) strncpy(iface_out, "ath0", iface_len - 1);
    if (gw_out && gw_len) strncpy(gw_out, "", gw_len - 1);
    if (mask_out && mask_len) strncpy(mask_out, "255.255.255.0", mask_len - 1);
    if (mac_out && mac_len) mac_out[0] = 0;

    FILE *f = fopen("/proc/net/route", "r");
    char default_iface[32] = {0};
    if (f) {
        char line[256];
        if (fgets(line, sizeof(line), f)) {
            while (fgets(line, sizeof(line), f)) {
                char ifname[32] = {0};
                unsigned long dest = 0, gw = 0, mask = 0;
                unsigned int flags = 0;
                int ref = 0, use = 0, metric = 0, mtu = 0, win = 0, irtt = 0;
                if (sscanf(line, "%31s %lx %lx %x %d %d %d %lx %d %d %d",
                           ifname, &dest, &gw, &flags, &ref, &use, &metric, &mask, &mtu, &win, &irtt) >= 3) {
                    if (dest == 0) {
                        strncpy(default_iface, ifname, sizeof(default_iface) - 1);
                        if (iface_out && iface_len) strncpy(iface_out, ifname, iface_len - 1);
                        if (gw_out && gw_len) {
                            unsigned char *b = (unsigned char *)&gw;
                            snprintf(gw_out, gw_len, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
                        }
                        if (mask_out && mask_len && mask != 0) {
                            unsigned char *m = (unsigned char *)&mask;
                            snprintf(mask_out, mask_len, "%u.%u.%u.%u", m[0], m[1], m[2], m[3]);
                        }
                        break;
                    }
                }
            }
        }
        fclose(f);
    }

    const char *active_if = default_iface[0] ? default_iface : "ath0";
    char mac_path[64];
    snprintf(mac_path, sizeof(mac_path), "/sys/class/net/%s/address", active_if);
    FILE *mf = fopen(mac_path, "r");
    if (!mf && strcmp(active_if, "ath0") != 0) {
        mf = fopen("/sys/class/net/ath0/address", "r");
    }
    if (mf) {
        if (fgets(mac_out, mac_len, mf)) {
            char *nl = strchr(mac_out, '\n'); if (nl) *nl = 0;
            nl = strchr(mac_out, '\r'); if (nl) *nl = 0;
        }
        fclose(mf);
    }
}

void net_get_iface_ip_mask_mac(const char *ifname,
                               char *ip_out, size_t ip_len,
                               char *mask_out, size_t mask_len,
                               char *mac_out, size_t mac_len) {
    if (ip_out && ip_len) ip_out[0] = '\0';
    if (mask_out && mask_len) mask_out[0] = '\0';
    if (mac_out && mac_len) mac_out[0] = '\0';

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return;

    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name) - 1);

    if (ip_out && ip_len && ioctl(sock, SIOCGIFADDR, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
        char a[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &sin->sin_addr, a, sizeof(a))) strncpy(ip_out, a, ip_len - 1);
    }
    if (mask_out && mask_len && ioctl(sock, SIOCGIFNETMASK, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_netmask;
        char a[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &sin->sin_addr, a, sizeof(a))) strncpy(mask_out, a, mask_len - 1);
    }
    if (mac_out && mac_len && ioctl(sock, SIOCGIFHWADDR, &ifr) == 0) {
        unsigned char *hw = (unsigned char *)ifr.ifr_hwaddr.sa_data;
        snprintf(mac_out, mac_len, "%02x:%02x:%02x:%02x:%02x:%02x",
                 hw[0], hw[1], hw[2], hw[3], hw[4], hw[5]);
    }
    close(sock);
}

int net_is_onboard_eth_device(const char *ifname) {
    if (strcmp(ifname, "eth1") == 0) {
        if (access("/usr/bin/network_switch.sh", F_OK) == 0) return 1;
        if (access("/sys/class/net/ethsw", F_OK) == 0) return 1;
        FILE *f = fopen(config_store_path("skin"), "r");
        if (f) {
            char buf[16] = {0};
            if (fgets(buf, sizeof(buf), f) && strstr(buf, "115")) {
                fclose(f);
                return 1;
            }
            fclose(f);
        }
        char path[64];
        snprintf(path, sizeof(path), "/sys/class/net/%s/carrier", ifname);
        f = fopen(path, "r");
        if (f) {
            char c = fgetc(f);
            fclose(f);
            if (c == '1') return 1;
        }
    }
    return 0;
}

/* The network interfaces; a test points it at a tree of its own */
#ifndef NET_SYSFS
#define NET_SYSFS "/sys/class/net"
#endif

int net_find_usb_eth_interface_ex(char *ifname_out, size_t ifname_len, int *is_onboard_out) {
    if (is_onboard_out) *is_onboard_out = 0;

    if (access(NET_SYSFS "/eth1", F_OK) == 0 && net_is_onboard_eth_device("eth1")) {
        if (ifname_out && ifname_len) {
            strncpy(ifname_out, "eth1", ifname_len - 1);
            ifname_out[ifname_len - 1] = '\0';
        }
        if (is_onboard_out) *is_onboard_out = 1;
        return 1;
    }

    DIR *d = opendir(NET_SYSFS);
    if (!d) return 0;
    struct dirent *de;
    int found = 0;
    char fallback_ifname[32] = {0};
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (strcmp(de->d_name, "lo") == 0 || strncmp(de->d_name, "ath", 3) == 0 ||
            strncmp(de->d_name, "wifi", 4) == 0) continue;
        if (strcmp(de->d_name, "eth0") == 0 || strcmp(de->d_name, "eth1") == 0) {
            /* A USB adapter plugged in again while its driver is loaded can keep eth0 or eth1
             * (start_usb_eth.sh renames at its start only): taken when nothing else is there.
             * Only a USB interface has bInterfaceClass; an onboard port has not, and the device
             * link is relative ("../../../1-1.2:1.0"), so its text names no bus. */
            char cls[320];
            snprintf(cls, sizeof(cls), NET_SYSFS "/%.31s/device/bInterfaceClass", de->d_name);
            if (!fallback_ifname[0] && access(cls, F_OK) == 0)
                snprintf(fallback_ifname, sizeof(fallback_ifname), "%.31s", de->d_name);
            continue;
        }
        if (strncmp(de->d_name, "eth", 3) == 0 || strncmp(de->d_name, "usb", 3) == 0) {
            if (ifname_out && ifname_len) {
                strncpy(ifname_out, de->d_name, ifname_len - 1);
                ifname_out[ifname_len - 1] = '\0';
            }
            found = 1;
            break;
        }
    }
    closedir(d);
    if (!found && fallback_ifname[0]) {
        if (ifname_out && ifname_len) {
            strncpy(ifname_out, fallback_ifname, ifname_len - 1);
            ifname_out[ifname_len - 1] = '\0';
        }
        found = 1;
    }
    return found;
}

int net_get_iface_carrier(const char *ifname) {
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/net/%s/carrier", ifname);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char c = fgetc(f);
    fclose(f);
    return (c == '1');
}

int net_get_usb_host_mode(void) {
    return (access("/sys/bus/usb/devices/usb1", F_OK) == 0);
}

void net_get_wifi_ssid(char *ssid_out, size_t ssid_len) {
    if (!ssid_out || !ssid_len) return;
    ssid_out[0] = '\0';
    static char s_cached_ssid[WIFI_SSID_TXT_MAX] = {0};
    static time_t s_last_ssid_check = 0;
    time_t now = time(NULL);
    if (s_last_ssid_check > 0 && (now - s_last_ssid_check) < 5) {
        strncpy(ssid_out, s_cached_ssid, ssid_len - 1);
        ssid_out[ssid_len - 1] = '\0';
        return;
    }
    char wifi_if[32], cmd[96];
    snprintf(cmd, sizeof(cmd), "/usr/sbin/wpa_cli -i %s status 2>/dev/null", platform_wifi_iface(wifi_if, sizeof(wifi_if)));
    FILE *f = popen(cmd, "r");
    if (f) {
        char line[256]; /* a name takes up to WIFI_SSID_TXT_MAX */
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "ssid=", 5) == 0) {
                char *s = line + 5;
                char *nl = strchr(s, '\n'); if (nl) *nl = '\0';
                nl = strchr(s, '\r'); if (nl) *nl = '\0';
                wifi_config_ssid_name(s, s_cached_ssid, sizeof(s_cached_ssid));
                s_last_ssid_check = now;
                snprintf(ssid_out, ssid_len, "%s", s_cached_ssid);
                break;
            }
        }
        pclose(f);
    }
}

int net_get_stored_wifi_psk(const char *ssid, char *psk_out, size_t psk_len) {
    if (!psk_out || !psk_len) return -1;
    psk_out[0] = '\0';
    char p1[256], p2[256];
    FILE *f = fopen(wifi_config_path(WIFI_CONF_PATH, p1, sizeof(p1)), "r");
    if (!f) f = fopen(wifi_config_path(WIFI_CONF_ATH0_PATH, p2, sizeof(p2)), "r");
    if (!f) return -1;
    char *text = malloc(16384);
    if (!text) {
        fclose(f);
        return -1;
    }
    size_t n = fread(text, 1, 16383, f);
    fclose(f);
    text[n] = '\0';
    /* the key of that very network: the file holds the fallbacks too (wifi_config.c) */
    int rc = wifi_config_psk_of(text, ssid, psk_out, psk_len);
    free(text);
    return rc;
}

static int freq_to_channel(int freq) {
    if (freq == 2484) return 14;
    if (freq >= 2412 && freq <= 2472) return (freq - 2407) / 5;
    if (freq >= 5170 && freq <= 5825) return (freq - 5000) / 5;
    return 0;
}

static void parse_wifi_security(const char *flags, char *sec, size_t sec_len) {
    if (!flags || !sec || sec_len == 0) return;
    if (strstr(flags, "WPA2") && strstr(flags, "WPA-")) {
        strncpy(sec, "WPA/WPA2", sec_len - 1);
    } else if (strstr(flags, "WPA3")) {
        strncpy(sec, "WPA3", sec_len - 1);
    } else if (strstr(flags, "SAE")) {
        /* wpa_supplicant shows WPA3-Personal as an RSN AKM: [WPA2-SAE-CCMP], mixed
         * [WPA2-PSK+SAE-CCMP] */
        strncpy(sec, strstr(flags, "PSK") ? "WPA2/WPA3" : "WPA3", sec_len - 1);
    } else if (strstr(flags, "WPA2")) {
        strncpy(sec, "WPA2", sec_len - 1);
    } else if (strstr(flags, "WPA")) {
        strncpy(sec, "WPA", sec_len - 1);
    } else if (strstr(flags, "WEP")) {
        strncpy(sec, "WEP", sec_len - 1);
    } else {
        strncpy(sec, "Open", sec_len - 1);
    }
    sec[sec_len - 1] = '\0';
}

#define MAX_SCAN_APS 64
struct wifi_ap_entry {
    char bssid[32];
    int frequency;
    int channel;
    int signal;
    char flags[128];
    char security[32];
    char ssid[WIFI_SSID_TXT_MAX]; /* as wpa_cli prints it: two names never look the same */
};

int net_scan_wifi_networks(cJSON *out_array) {
    if (!out_array) return 0;
    system("/usr/sbin/wpa_cli -i ath0 scan >/dev/null 2>&1 &");
    usleep(200000);

    FILE *f = popen("/usr/sbin/wpa_cli -i ath0 scan_results 2>/dev/null", "r");
    if (!f) return 0;

    struct wifi_ap_entry aps[MAX_SCAN_APS];
    int count = 0;
    char line[512]; /* the longest name (WIFI_SSID_TXT_MAX) after long flags */

    while (fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\r'); if (nl) *nl = '\0';
        nl = strchr(line, '\n'); if (nl) *nl = '\0';
        if (!line[0]) continue;

        char *bssid = line; /* the header line has no tab */
        char *t1 = strchr(bssid, '\t');
        if (!t1) continue;
        *t1 = '\0';

        char *freq_str = t1 + 1;
        char *t2 = strchr(freq_str, '\t');
        if (!t2) continue;
        *t2 = '\0';

        char *sig_str = t2 + 1;
        char *t3 = strchr(sig_str, '\t');
        if (!t3) continue;
        *t3 = '\0';

        char *flags = t3 + 1;
        char *t4 = strchr(flags, '\t');
        char *ssid = t4 ? t4 + 1 : "";
        if (t4) *t4 = '\0';

        if (!ssid[0]) continue;

        int freq = atoi(freq_str);
        int sig = atoi(sig_str);
        int chan = freq_to_channel(freq);

        int existing_idx = -1;
        for (int i = 0; i < count; i++) {
            if (strcmp(aps[i].ssid, ssid) == 0) {
                existing_idx = i;
                break;
            }
        }

        if (existing_idx >= 0) {
            if (sig > aps[existing_idx].signal) {
                aps[existing_idx].signal = sig;
                aps[existing_idx].frequency = freq;
                aps[existing_idx].channel = chan;
                strncpy(aps[existing_idx].bssid, bssid, sizeof(aps[existing_idx].bssid) - 1);
                aps[existing_idx].bssid[sizeof(aps[existing_idx].bssid) - 1] = '\0';
                strncpy(aps[existing_idx].flags, flags, sizeof(aps[existing_idx].flags) - 1);
                aps[existing_idx].flags[sizeof(aps[existing_idx].flags) - 1] = '\0';
                parse_wifi_security(flags, aps[existing_idx].security, sizeof(aps[existing_idx].security));
            }
        } else if (count < MAX_SCAN_APS) {
            strncpy(aps[count].ssid, ssid, sizeof(aps[count].ssid) - 1);
            aps[count].ssid[sizeof(aps[count].ssid) - 1] = '\0';
            strncpy(aps[count].bssid, bssid, sizeof(aps[count].bssid) - 1);
            aps[count].bssid[sizeof(aps[count].bssid) - 1] = '\0';
            aps[count].frequency = freq;
            aps[count].channel = chan;
            aps[count].signal = sig;
            strncpy(aps[count].flags, flags, sizeof(aps[count].flags) - 1);
            aps[count].flags[sizeof(aps[count].flags) - 1] = '\0';
            parse_wifi_security(flags, aps[count].security, sizeof(aps[count].security));
            count++;
        }
    }
    pclose(f);

    for (int i = 0; i < count - 1; i++) {
        for (int j = i + 1; j < count; j++) {
            if (aps[j].signal > aps[i].signal) {
                struct wifi_ap_entry tmp = aps[i];
                aps[i] = aps[j];
                aps[j] = tmp;
            }
        }
    }

    for (int i = 0; i < count; i++) {
        char ssid[WIFI_SSID_TXT_MAX];
        wifi_config_ssid_name(aps[i].ssid, ssid, sizeof(ssid));
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "ssid", ssid);
        cJSON_AddStringToObject(item, "bssid", aps[i].bssid);
        cJSON_AddNumberToObject(item, "signal", aps[i].signal);
        cJSON_AddNumberToObject(item, "channel", aps[i].channel);
        cJSON_AddNumberToObject(item, "frequency", aps[i].frequency);
        cJSON_AddStringToObject(item, "security", aps[i].security);
        cJSON_AddStringToObject(item, "flags", aps[i].flags);
        cJSON_AddItemToArray(out_array, item);
    }
    return count;
}

/* The test itself (lock, files, wait, restore) is in wifi_config.c, shared with hub_util */
int net_test_wifi_connection_country(const char *ssid, const char *psk, int is_open, int hidden, const char *country,
                                     char *err_msg, size_t err_len) {
    return wifi_config_test_country(ssid, psk, is_open, hidden, country, err_msg, err_len);
}

int net_test_wifi_connection(const char *ssid, const char *psk, int is_open, int hidden, char *err_msg, size_t err_len) {
    return net_test_wifi_connection_country(ssid, psk, is_open, hidden, NULL, err_msg, err_len);
}

/* Whether a datagram's source is on a link of this Hub: loopback, or inside the subnet of one
 * of its IPv4 interfaces. The discovery responders (mDNS, SSDP) answer a unicast query only
 * then (RFC 6762 section 11): a spoofed or routed source would otherwise get the answer,
 * which turns the Hub into a small traffic reflector and shows its details to any host. */
int net_source_is_local(const struct sockaddr_in *from) {
    if (!from || from->sin_family != AF_INET) return 0;
    uint32_t src = ntohl(from->sin_addr.s_addr);
    if ((src >> 24) == 127) return 1;
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return 0;
    int local = 0;
    for (struct ifaddrs *ifa = list; ifa && !local; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || !ifa->ifa_netmask || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (!(ifa->ifa_flags & IFF_UP)) continue;
        uint32_t addr = ntohl(((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr);
        uint32_t mask = ntohl(((const struct sockaddr_in *)ifa->ifa_netmask)->sin_addr.s_addr);
        if (mask && (src & mask) == (addr & mask)) local = 1;
    }
    freeifaddrs(list);
    return local;
}

int net_source_is_private(const struct sockaddr_in *from) {
    if (!from || from->sin_family != AF_INET) return 0;
    uint32_t src = ntohl(from->sin_addr.s_addr);
    if ((src >> 24) == 10 || (src >> 20) == 0xAC1 || (src >> 16) == 0xC0A8 || (src >> 16) == 0xA9FE) return 1;
    return net_source_is_local(from);
}

void net_sanitize_hostname(const char *hub_name, char *out, size_t out_len) {
    if (!out || out_len == 0) return;
    if (!hub_name || !hub_name[0] || strcmp(hub_name, "Harmony Hub") == 0) {
        snprintf(out, out_len, "%s", "HarmonyHub");
        return;
    }
    size_t max_len = out_len - 1;
    if (max_len > 63) max_len = 63;
    size_t pos = 0;
    int pending_dash = 0;
    for (const unsigned char *p = (const unsigned char *)hub_name; *p && pos < max_len; p++) {
        unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            if (pending_dash && pos > 0) {
                out[pos++] = '-';
                if (pos >= max_len) break;
            }
            pending_dash = 0;
            out[pos++] = (char)c;
        } else if (pos > 0) {
            pending_dash = 1;
        }
    }
    while (pos > 0 && out[pos - 1] == '-') pos--;
    if (pos == 0) {
        snprintf(out, out_len, "%s", "HarmonyHub");
        return;
    }
    out[pos] = '\0';
}

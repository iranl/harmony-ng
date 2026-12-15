#ifndef HUB_NETWORK_UTIL_H
#define HUB_NETWORK_UTIL_H

#include <stddef.h>
#include "cJSON.h"

struct sockaddr_in;

#ifdef __cplusplus
extern "C" {
#endif

void net_get_local_ip(int sock_fd, char *buf, size_t max_len);
void net_get_network_details(char *iface_out, size_t iface_len,
                             char *gw_out, size_t gw_len,
                             char *mask_out, size_t mask_len,
                             char *mac_out, size_t mac_len);
void net_get_iface_ip_mask_mac(const char *ifname,
                               char *ip_out, size_t ip_len,
                               char *mask_out, size_t mask_len,
                               char *mac_out, size_t mac_len);
int net_is_onboard_eth_device(const char *ifname);
int net_find_usb_eth_interface_ex(char *ifname_out, size_t ifname_len, int *is_onboard_out);
int net_get_iface_carrier(const char *ifname);
int net_get_usb_host_mode(void);
void net_get_wifi_ssid(char *ssid_out, size_t ssid_len);
/* The stored key of the network named ssid (wpa_supplicant.conf holds the fallback networks
 * too): 0, or -1 when that network has none stored */
int net_get_stored_wifi_psk(const char *ssid, char *psk_out, size_t psk_len);
int net_scan_wifi_networks(cJSON *out_array);
int net_test_wifi_connection(const char *ssid, const char *psk, int is_open, int hidden, char *err_msg, size_t err_len);
int net_test_wifi_connection_country(const char *ssid, const char *psk, int is_open, int hidden, const char *country,
                                     char *err_msg, size_t err_len);
int net_source_is_local(const struct sockaddr_in *from);
/* 1 when from is local (above) or a private IPv4 address: 10/8, 172.16/12, 192.168/16, 169.254/16 */
int net_source_is_private(const struct sockaddr_in *from);
/* Sanitize hub_name into an RFC 1123 hostname (max 63 chars, default "HarmonyHub"). */
void net_sanitize_hostname(const char *hub_name, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* HUB_NETWORK_UTIL_H */

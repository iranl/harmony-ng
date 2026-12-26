/*
 * The SSDP responder (Hub build, not the loopback one of the test build) and the Hub's address: it
 * starts before the network has one, as at every boot, and the address changes later. The group
 * must be joined on, and the NOTIFY sent from, the address of the moment. No packet leaves: bind,
 * setsockopt and sendto are recorded here.
 */
#include "hub_ssdp.h"
#include "hub_info.h"
#include "hub_network_util.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

static char g_test_ip[32];   /* the interface's address, "" = none yet */
static char g_joined[32], g_mcast_if[32], g_notify[600];
static int g_notifies, g_bind_fails;
static long g_now_s = 1000;

const char *hub_info_id(void) { return "20140101120000-000001"; }
int config_store_get_settings(struct hub_settings *s) { memset(s, 0, sizeof(*s)); s->legacy_enabled = 1; return 0; }
void net_get_network_details(char *i, size_t il, char *g, size_t gl, char *m, size_t ml, char *mac, size_t macl) {
    (void)gl; (void)ml; (void)macl;
    snprintf(i, il, "%s", g_test_ip[0] ? "ath0" : "");
    g[0] = m[0] = mac[0] = '\0';
}
void net_get_iface_ip_mask_mac(const char *n, char *ip, size_t il, char *m, size_t ml, char *mac, size_t macl) {
    (void)n; (void)ml; (void)macl;
    snprintf(ip, il, "%s", g_test_ip);
    m[0] = mac[0] = '\0';
}
int net_source_is_private(const struct sockaddr_in *from) { (void)from; return 1; }

int __wrap_clock_gettime(clockid_t id, struct timespec *ts);
int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
    (void)id;
    ts->tv_sec = g_now_s;
    ts->tv_nsec = 0;
    return 0;
}
int __wrap_bind(int fd, const struct sockaddr *a, socklen_t l);
int __wrap_bind(int fd, const struct sockaddr *a, socklen_t l) { (void)fd; (void)a; (void)l; return g_bind_fails ? -1 : 0; }
int __wrap_setsockopt(int fd, int level, int name, const void *v, socklen_t l);
int __wrap_setsockopt(int fd, int level, int name, const void *v, socklen_t l) {
    (void)fd; (void)l;
    if (level == IPPROTO_IP && name == IP_ADD_MEMBERSHIP)
        inet_ntop(AF_INET, &((const struct ip_mreq *)v)->imr_interface, g_joined, sizeof(g_joined));
    if (level == IPPROTO_IP && name == IP_MULTICAST_IF) inet_ntop(AF_INET, v, g_mcast_if, sizeof(g_mcast_if));
    return 0;
}
ssize_t __wrap_sendto(int fd, const void *b, size_t n, int f, const struct sockaddr *a, socklen_t l);
ssize_t __wrap_sendto(int fd, const void *b, size_t n, int f, const struct sockaddr *a, socklen_t l) {
    (void)fd; (void)f; (void)a; (void)l;
    g_notifies++;
    snprintf(g_notify, sizeof(g_notify), "%.*s", (int)n, (const char *)b);
    return (ssize_t)n;
}

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s (line %d)\n", msg, __LINE__); } } while (0)

static int on_address(const char *ip) {
    char location[80];
    snprintf(location, sizeof(location), "LOCATION: http://%s:8088/", ip);
    return strcmp(g_joined, ip) == 0 && strcmp(g_mcast_if, ip) == 0 && strstr(g_notify, "ssdp:alive") && strstr(g_notify, location);
}

static void run(int seconds) {
    for (int i = 0; i < seconds; i++) {
        g_now_s++;
        hub_ssdp_tick();
    }
}

int main(void) {
    printf("ssdp address test\n");
    CHECK(hub_ssdp_init(SSDP_PORT, 8088) == 0 && hub_ssdp_fd() >= 0, "started without an address");
    run(30);
    snprintf(g_test_ip, sizeof(g_test_ip), "192.0.2.10");
    run(11);
    CHECK(on_address("192.0.2.10"), "the first address: group joined on it and announced");
    CHECK(hub_ssdp_fd() >= 0, "the responder still runs");

    snprintf(g_test_ip, sizeof(g_test_ip), "192.0.2.77");
    run(11);
    CHECK(on_address("192.0.2.77"), "another address: group joined on it and announced");

    g_bind_fails = 1;
    snprintf(g_test_ip, sizeof(g_test_ip), "192.0.2.10");
    run(11);
    CHECK(hub_ssdp_fd() < 0, "the socket cannot be opened on a new address");
    g_bind_fails = 0;
    run(11);
    CHECK(hub_ssdp_fd() >= 0 && on_address("192.0.2.10"), "it is tried again");
    snprintf(g_test_ip, sizeof(g_test_ip), "192.0.2.77");
    run(11);

    int before = g_notifies;
    run(800);
    CHECK(g_notifies == before, "the same address: nothing sent before the 900 s");
    run(110);
    CHECK(g_notifies == before + 1 && on_address("192.0.2.77"), "one NOTIFY after 900 s");

    if (g_failures) { printf("%d check(s) FAILED\n", g_failures); return 1; }
    printf("All ssdp address checks passed\n");
    return 0;
}

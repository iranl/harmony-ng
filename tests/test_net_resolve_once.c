/*
 * net_action.c (product build, no TEST_HARNESS): a device's host is resolved once per send, and
 * the connection goes to the address that was checked.
 *
 * getaddrinfo() and connect() are replaced here, so no packet leaves the machine. The name
 * "rebind.test" answers 192.0.2.7 (not the Hub) at the first lookup and 127.0.0.1 (the Hub
 * itself) at every later one, as a DNS server under someone else's control could:
 * - plain TCP: one lookup of the name, and no connection to 127.0.0.1;
 * - TLS (hub_fetch): one lookup, and hub_fetch gets the checked address with --connect-to;
 * - a name that answers 127.0.0.1 at once is refused, nothing is sent.
 * Before the fix the send resolved the name a second time and connected to 127.0.0.1.
 *
 * And a command that failed: only one that never went out is taken back from the device state
 * (dcmd_never_sent()). One whose connection broke while it was written may have reached the device.
 */
#include "../payload/source/net_action.c"
#include "ha_command.h"
#include "hub_events.h"

int g_dry_run = 0;
__thread ha_send_ctx_t *g_ha_ctx;
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }

static int s_lookups;           /* lookups of "rebind.test" / "local.test" */
static int s_loopback_connects; /* connect() calls to 127.x */
static int s_connects;
static int s_connect_ok;        /* connect() succeeds, and the first write fails: there is no connection */
static int s_connect_dead;      /* the next connect() succeeds, quiet until the write, which fails */
static const char *s_fetch_status; /* what hub_fetch writes to its status file */
static char s_fetch_args[1024]; /* hub_fetch's argument list, joined */

static struct addrinfo *make_ai(const char *ip, const char *service)
{
    struct addrinfo *ai = calloc(1, sizeof *ai);
    struct sockaddr_in *sin = calloc(1, sizeof *sin);
    sin->sin_family = AF_INET;
    sin->sin_port = htons(service ? (uint16_t)atoi(service) : 0);
    inet_pton(AF_INET, ip, &sin->sin_addr);
    ai->ai_family = AF_INET;
    ai->ai_socktype = SOCK_STREAM;
    ai->ai_protocol = IPPROTO_TCP;
    ai->ai_addr = (struct sockaddr *)sin;
    ai->ai_addrlen = sizeof *sin;
    return ai;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res)
{
    struct in_addr tmp;
    *res = NULL;
    if (!node) return EAI_NONAME;
    if (strcmp(node, "rebind.test") == 0) {
        if (hints && (hints->ai_flags & AI_NUMERICHOST)) return EAI_NONAME;
        *res = make_ai(s_lookups++ == 0 ? "192.0.2.7" : "127.0.0.1", service);
        return 0;
    }
    if (strcmp(node, "local.test") == 0) {
        if (hints && (hints->ai_flags & AI_NUMERICHOST)) return EAI_NONAME;
        s_lookups++;
        *res = make_ai("127.0.0.1", service);
        return 0;
    }
    if (inet_pton(AF_INET, node, &tmp) == 1) {
        *res = make_ai(node, service);
        return 0;
    }
    return EAI_NONAME;
}

void freeaddrinfo(struct addrinfo *res)
{
    while (res) {
        struct addrinfo *n = res->ai_next;
        free(res->ai_addr);
        free(res);
        res = n;
    }
}

static int s_pair[2];

int connect(int fd, const struct sockaddr *sa, socklen_t len)
{
    (void)len;
    s_connects++;
    if (sa->sa_family == AF_INET &&
            (ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr) >> 24) == 127)
        s_loopback_connects++;
    if (s_connect_dead) {
        s_connect_dead = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, s_pair) != 0) return -1;
        shutdown(s_pair[0], SHUT_WR);
        dup2(s_pair[0], fd);
        close(s_pair[0]);
        return 0;
    }
    if (s_connect_ok) return 0;
    errno = ECONNREFUSED;
    return -1;
}

/* the rest of net_action.c's world */
const char *config_store_path(const char *rel)
{
    static char p[256];
    snprintf(p, sizeof p, "/nonexistent/%s", rel);
    return p;
}
int hub_fetch_available(void) { return 1; }
const char *hub_fetch_path(void) { return "/nonexistent/hub_fetch"; }
int run_argv_limited(char *const argv[], const char *watch_path, long max_bytes, unsigned int max_ms)
{
    (void)watch_path;
    (void)max_bytes;
    (void)max_ms;
    s_fetch_args[0] = '\0';
    for (int i = 0; argv[i]; i++) {
        strncat(s_fetch_args, argv[i], sizeof s_fetch_args - strlen(s_fetch_args) - 2);
        strcat(s_fetch_args, " ");
        if (s_fetch_status && strcmp(argv[i], "--status-file") == 0) {
            FILE *f = fopen(argv[i + 1], "w");
            if (f) {
                fputs(s_fetch_status, f);
                fclose(f);
            }
        }
    }
    return 1; /* hub_fetch "ran" without a status file: an error for the caller */
}

static int failures;

static void check(int ok, const char *what)
{
    printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

static net_job *tcp_job(const char *host, int tls)
{
    net_job *j = calloc(1, sizeof *j);
    j->kind = NET_KIND_TCP;
    snprintf(j->host, sizeof j->host, "%s", host);
    j->port = 7;
    j->tls = tls;
    j->verify = NET_TLS_INSECURE;
    j->timeout_ms = 1000;
    j->sync = 1;
    j->payload = strdup("x");
    j->payload_len = 1;
    snprintf(j->label, sizeof j->label, "Test (99) X");
    return j;
}

static unsigned s_undone;
static void undone(unsigned seq) { s_undone = seq; }

/* 1 when the command of the job, which fails, is taken back from the device state */
static int taken_back(net_job *j)
{
    static unsigned seq;
    dcmd_begin("99", "Test", "PowerOff", "", 0);
    dcmd_set_seq(++seq);
    j->event = dcmd_take();
    s_undone = 0;
    job_run(j);
    if (j->sync) check(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(j->result, "ok")), "the send fails");
    job_free(j);
    return s_undone == seq;
}

static void t_never_sent(void)
{
    dcmd_set_undone_listener(undone);
    for (int http = 0; http < 2; http++) {
        for (int written = 0; written < 2; written++) {
            net_job *j = tcp_job("192.0.2.7", 0);
            if (http) {
                j->kind = NET_KIND_HTTP;
                snprintf(j->method, sizeof j->method, "GET");
                j->url = strdup("http://192.0.2.7:7/off");
            }
            s_connect_ok = written;
            check(taken_back(j) == !written, written ? "a connection that breaks while it is written: it may have arrived"
                                                     : "no connection: it never went out");
        }
    }
    /* tcpCloseDelayMs: the held connection is dead, so the command goes to a new one */
    for (int again = 0; again < 2; again++) {
        net_conn_opts opts;
        char pin[NET_PIN_HEX_LEN + 1], err[160];
        memset(&opts, 0, sizeof opts);
        opts.timeout_ms = 1000;
        opts.connect_addrs = "192.0.2.7";
        s_connect_dead = 1;
        net_conn *held = net_conn_open("192.0.2.7", 7, &opts, pin, err, sizeof err);
        check(held != NULL, "a held connection");
        if (!held) continue;
        linger_add(held, "192.0.2.7", 7, mono_ms() + 60000);
        net_job *j = tcp_job("192.0.2.7", 0);
        j->sync = 0;
        j->close_delay_ms = 1000;
        s_connect_ok = again;
        s_connects = 0;
        check(taken_back(j) == !again, again ? "a new one that breaks while it is written: it may have arrived"
                                             : "no new one: it never went out");
        check(s_connects > 0 && !linger_next(), "the held one was tried first, then a new one");
        close(s_pair[1]);
    }
    s_connect_ok = 0;
    s_fetch_status = "status=0\nfingerprint=\nsent=0\nerror=connection refused\n";
    check(taken_back(tcp_job("192.0.2.7", 1)), "TLS: hub_fetch says it did not send it");
    s_fetch_status = "status=0\nfingerprint=\nsent=1\nerror=read timed out\n";
    check(!taken_back(tcp_job("192.0.2.7", 1)), "TLS: it did, and got no answer");
    s_fetch_status = NULL;
    check(!taken_back(tcp_job("192.0.2.7", 1)), "TLS: it says nothing");
    dcmd_set_undone_listener(NULL);
}

int main(void)
{
    net_job *j = tcp_job("rebind.test", 0);
    s_lookups = s_connects = s_loopback_connects = 0;
    job_run(j);
    check(s_lookups == 1, "plain TCP: the name is resolved once");
    check(s_connects >= 1 && s_loopback_connects == 0, "plain TCP: the connection goes to the checked address, not 127.0.0.1");
    job_free(j);

    j = tcp_job("rebind.test", 1);
    s_lookups = s_connects = s_loopback_connects = 0;
    job_run(j);
    check(s_lookups == 1, "TLS: the name is resolved once");
    check(strstr(s_fetch_args, " --connect-to 192.0.2.7 ") != NULL, "TLS: hub_fetch gets the checked address");
    check(strstr(s_fetch_args, " rebind.test 7 ") != NULL, "TLS: hub_fetch keeps the name (SNI)");
    job_free(j);

    j = tcp_job("local.test", 0);
    s_lookups = s_connects = s_loopback_connects = 0;
    job_run(j);
    const char *err = jstr(j->result, "error");
    check(strstr(err, "Hub itself") != NULL, "a name for 127.0.0.1 is refused");
    check(s_connects == 0, "nothing is sent to it");
    job_free(j);

    t_never_sent();

    if (failures) {
        printf("net resolve once: %d FAILED\n", failures);
        return 1;
    }
    printf("all net resolve once checks passed\n");
    return 0;
}

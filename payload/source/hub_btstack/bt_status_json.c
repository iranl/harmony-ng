#include "bt_status_json.h"
#include "bt_pages.h"
#include <string.h>

/* A JSON string: quotes, backslashes and control characters escaped (a host name may hold
 * any of them; written raw they made the whole file unparsable) */
static void put_str(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', f);
            fputc(*p, f);
        } else if (*p < 0x20) {
            fprintf(f, "\\u%04x", *p);
        } else {
            fputc(*p, f);
        }
    }
    fputc('"', f);
}

/* ["keyboard", "media", "mouse"] for the BT_PAGE_* bits set */
static void put_pages(FILE *f, uint8_t pg) {
    const char *sep = "";
    fputc('[', f);
    if (pg & BT_PAGE_KBD) { fprintf(f, "%s\"keyboard\"", sep); sep = ", "; }
    if (pg & BT_PAGE_MEDIA) { fprintf(f, "%s\"media\"", sep); sep = ", "; }
    if (pg & BT_PAGE_MOUSE) fprintf(f, "%s\"mouse\"", sep);
    fputc(']', f);
}

const char *bt_link_end_name(uint8_t end) {
    switch (end) {
        case BT_LINK_END_HOST: return "host";
        case BT_LINK_END_HUB: return "hub";
        case BT_LINK_END_TIMEOUT: return "timeout";
        case BT_LINK_END_FAILED: return "failed";
        default: return NULL;
    }
}

uint8_t bt_link_end_open_failed(uint8_t status, bool hub_close) {
    if (hub_close || status == 0x16) return BT_LINK_END_HUB; /* cancelled: connection terminated by local host */
    switch (status) {
        case 0x04: /* page timeout: nobody answered the page */
        case 0x08: /* connection timeout */
            return BT_LINK_END_TIMEOUT;
        /* 0x10 (accept timeout), 0x22 (LMP response timeout) and 0x69 (L2CAP request not
         * answered) come after the host's radio answered the page: a host that keeps its radio up
         * in standby stays on (13.2), so they are only "failed" */
        default:
            return BT_LINK_END_FAILED;
    }
}

uint8_t bt_link_end_acl(uint8_t reason, bool hub_close) {
    return (hub_close || reason == 0x16) ? BT_LINK_END_HUB : BT_LINK_END_HOST;
}

void bt_status_write(FILE *f, const bt_status_view_t *v) {
    fprintf(f, "{\n");
    fprintf(f, "  \"backend\": \"btstack\",\n");
    fprintf(f, "  \"pid\": %d,\n", v->pid);
    if (v->instance) {
        fprintf(f, "  \"instance\": "); put_str(f, v->instance); fprintf(f, ",\n");
        fprintf(f, "  \"hci\": %d,\n", v->hci);
        fprintf(f, "  \"addr\": "); put_str(f, v->local_addr); fprintf(f, ",\n");
        fprintf(f, "  \"manufacturer\": %d,\n", v->manufacturer);
        fprintf(f, "  \"roles\": [");
        const char *p = v->roles ? v->roles : "";
        int first = 1;
        while (*p) {
            size_t n = strcspn(p, ",");
            if (n > 0 && n < 32) {
                char role[32];
                memcpy(role, p, n);
                role[n] = 0;
                if (!first) fputs(", ", f);
                put_str(f, role);
                first = 0;
            }
            p += n;
            if (*p == ',') p++;
        }
        fprintf(f, "],\n");
    }
    fprintf(f, "  \"state\": "); put_str(f, v->state); fprintf(f, ",\n");
    fprintf(f, "  \"target\": "); put_str(f, v->target); fprintf(f, ",\n");
    fprintf(f, "  \"last_button\": "); put_str(f, v->last_button); fprintf(f, ",\n");
    fprintf(f, "  \"last_seen\": %ld,\n", v->last_seen);
    fprintf(f, "  \"remote\": {\n");
    fprintf(f, "    \"connected\": %s,\n", v->remote_connected ? "true" : "false");
    fprintf(f, "    \"addr\": "); put_str(f, v->remote_addr); fprintf(f, "\n");
    fprintf(f, "  },\n");
    fprintf(f, "  \"host\": {\n");
    fprintf(f, "    \"connected\": %s,\n", v->host_connected ? "true" : "false");
    fprintf(f, "    \"addr\": "); put_str(f, v->host_addr); fprintf(f, ",\n");
    fprintf(f, "    \"name\": "); put_str(f, v->host_name); fprintf(f, ",\n");
    fprintf(f, "    \"pairing\": %s\n", v->host_pairing ? "true" : "false");
    fprintf(f, "  },\n");
    fprintf(f, "  \"pin\": {\"state\": "); put_str(f, v->pin_state ? v->pin_state : "none");
    fprintf(f, ", \"addr\": "); put_str(f, v->pin_addr);
    fprintf(f, ", \"name\": "); put_str(f, v->pin_name);
    fprintf(f, ", \"reason\": ");
    if (v->pin_reason) put_str(f, v->pin_reason);
    else fprintf(f, "null");
    fprintf(f, "},\n");
    if (v->classic_input_addr[0] || v->classic_input_pairing) {
        fprintf(f, "  \"classic_input\": {\"scoped_mapping\": true, \"addr\": "); put_str(f, v->classic_input_addr);
        fprintf(f, ", \"connected\": %s, \"pairing\": %s},\n", v->classic_input_connected ? "true" : "false",
                v->classic_input_pairing ? "true" : "false");
    }
    fprintf(f, "  \"hosts\": [\n");
    for (int i = 0; i < v->nhosts && i < BT_STATUS_MAX_HOSTS; i++) {
        const bt_status_host_t *h = &v->hosts[i];
        if (i) fprintf(f, ",\n");
        fprintf(f, "    {\"addr\": "); put_str(f, h->addr);
        fprintf(f, ", \"name\": "); put_str(f, h->name);
        fprintf(f, ", \"connected\": %s, \"paired\": %s, \"cid\": %u, \"profile\": ",
                h->connected ? "true" : "false", h->paired ? "true" : "false", (unsigned)h->cid);
        put_str(f, h->profile ? h->profile : "keyboard");
        bool ps3 = h->profile && strcmp(h->profile, "ps3") == 0;
        fprintf(f, ", \"pages\": ");
        put_pages(f, ps3 ? 0 : (h->pages ? h->pages : BT_PAGES_ALL));
        fprintf(f, ", \"paired_pages\": ");
        put_pages(f, ps3 ? 0 : (h->paired_pages ? h->paired_pages : BT_PAGES_ALL));
        fprintf(f, ", \"link_end\": ");
        const char *end = bt_link_end_name(h->link_end);
        if (end) put_str(f, end);
        else fprintf(f, "null");
        fprintf(f, ", \"link_ms\": %llu", h->link_ms);
        fputc('}', f);
    }
    fprintf(f, "\n  ]\n");
    fprintf(f, "}\n");
}

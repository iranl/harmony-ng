/* hub_btstack's bt_page <target> [spoof] (a plugin's IPC command), against the fake BTstack
 * (bt_fake_btstack.h): the command that changes BD_ADDR for the page depends on the controller.
 *
 * Checks:
 *   - CSR (the Hub's CSR8811): the BCCMD write of the address, then Create Connection; the
 *     original address is written back after Connection Complete
 *   - Broadcom, Cypress and Infineon (a Raspberry Pi's controller): Write_BD_ADDR (0xFC01) with
 *     the address in HCI order, and the same restore. The CSR command used to go to every
 *     controller, and the log said the address had been changed.
 *   - another manufacturer: the page is dropped (nothing sent) and the next page is not busy
 *   - without a spoof address no vendor command is sent, whatever the controller
 *   - a page with no Connection Complete ends at its timer and restores the address
 *   - a spoof command the stack does not send drops the page
 *   - the controller's own address from bt_bd_addr.conf (a Raspberry Pi's Broadcom chip starts
 *     with a placeholder address): the file is read only when it holds one address that is not
 *     zero, and the command BTstack sends at power on fits the controller (Write_BD_ADDR on
 *     Broadcom, BCCMD on CSR, Read_BD_ADDR and a log line on any other) */
#define TEST_DIR "/tmp/hng_bt_page_test"
#define DAEMON_PORT 9246 /* nothing listens */
#include "bt_fake_btstack.h"

#include "../payload/source/hub_btstack/bt_state.c"
#include "../payload/source/hub_btstack/bt_paths.c"
#include "../payload/source/hub_btstack/bt_instance.c"
#include "../payload/source/bt_adapters.c"
#include "../payload/source/hub_btstack/bt_hid.c"
#if __has_include("../payload/source/hub_btstack/bt_hid_queue.c")
#include "../payload/source/hub_btstack/bt_hid_queue.c"
#endif
#include "../payload/source/hub_btstack/bt_cmd.c"
#include "../payload/source/hub_btstack/bt_reply.c"
#include "../payload/source/hub_btstack/bt_pairing.c"

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static const uint8_t TARGET[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};
static const uint8_t LOCAL[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
#define TARGET_STR "AA:BB:CC:DD:EE:01"
#define SPOOF_STR "12:34:56:78:9A:BC"
static const uint8_t SPOOF[6] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};

static void reset_hci(void) { s_hci_n = 0; s_hci_send_result = 0; }

static uint16_t opcode(int i) { return (uint16_t)(s_hci_pkts[i][0] | (s_hci_pkts[i][1] << 8)); }

/* Write_BD_ADDR (Broadcom): 01 FC 06, then the address least significant byte first */
static bool is_bcm_write(int i, const uint8_t *a) {
    if (i >= s_hci_n || s_hci_lens[i] != 9 || opcode(i) != 0xFC01 || s_hci_pkts[i][2] != 6) return false;
    for (int k = 0; k < 6; k++) {
        if (s_hci_pkts[i][3 + k] != a[5 - k]) return false;
    }
    return true;
}

/* BCCMD (CSR): 00 FC, 25 parameter bytes, the address in the PS key's word order */
static bool is_csr_write(int i, const uint8_t *a) {
    if (i >= s_hci_n || s_hci_lens[i] != 28 || opcode(i) != 0xFC00 || s_hci_pkts[i][2] != 25) return false;
    const uint8_t *p = s_hci_pkts[i];
    return p[20] == a[3] && p[21] == 0 && p[22] == a[5] && p[23] == a[4] &&
           p[24] == a[2] && p[25] == 0 && p[26] == a[1] && p[27] == a[0];
}

static bool is_create_connection(int i) {
    if (i >= s_hci_n || s_hci_lens[i] != 16 || opcode(i) != 0x0405) return false;
    for (int k = 0; k < 6; k++) {
        if (s_hci_pkts[i][3 + k] != TARGET[5 - k]) return false;
    }
    return true;
}

static void complete_page(void) { bt_page_on_complete(TARGET, 0x04 /* page timeout */, HCI_CON_HANDLE_INVALID); }

static void spoofed_page(uint16_t manufacturer, const char *name) {
    printf("[-] %s controller\n", name);
    s_fake_manufacturer = manufacturer;
    reset_hci();
    execute_btstack_cmd("bt_page " TARGET_STR " " SPOOF_STR);
    bool bcm = manufacturer != BLUETOOTH_COMPANY_ID_CAMBRIDGE_SILICON_RADIO;
    CHECK(s_hci_n == 2, "two commands sent (%d)", s_hci_n);
    CHECK(bcm ? is_bcm_write(0, SPOOF) : is_csr_write(0, SPOOF), "the address is changed with the %s command",
          bcm ? "Write_BD_ADDR" : "BCCMD");
    CHECK(is_create_connection(1), "then Create Connection to the target");
    complete_page();
    CHECK(s_hci_n == 3 && (bcm ? is_bcm_write(2, LOCAL) : is_csr_write(2, LOCAL)),
          "the original address is written back after Connection Complete");
    CHECK(!s_page_active && !s_page_spoofed, "the page has ended");
}

int main(void) {
    if (system("rm -rf " TEST_DIR " && mkdir -p " TEST_DIR) != 0) return 1;
    memcpy(s_fake_local_addr, LOCAL, 6);

    spoofed_page(BLUETOOTH_COMPANY_ID_CAMBRIDGE_SILICON_RADIO, "CSR");
    spoofed_page(BLUETOOTH_COMPANY_ID_BROADCOM_CORPORATION, "Broadcom");
    spoofed_page(BLUETOOTH_COMPANY_ID_CYPRESS_SEMICONDUCTOR, "Cypress");
    spoofed_page(BLUETOOTH_COMPANY_ID_INFINEON_TECHNOLOGIES_AG, "Infineon");

    printf("[-] a controller with no known command\n");
    s_fake_manufacturer = 0x005D; /* Realtek */
    reset_hci();
    execute_btstack_cmd("bt_page " TARGET_STR " " SPOOF_STR);
    CHECK(s_hci_n == 0, "nothing is sent: the page is dropped");
    CHECK(!s_page_active && !s_page_timer.armed, "no page is left running");
    execute_btstack_cmd("bt_page " TARGET_STR);
    CHECK(s_hci_n == 1 && is_create_connection(0), "a page without a spoof address still goes");
    complete_page();
    CHECK(s_hci_n == 1, "and nothing is restored after it");

    printf("[-] no spoof address\n");
    s_fake_manufacturer = BLUETOOTH_COMPANY_ID_BROADCOM_CORPORATION;
    reset_hci();
    execute_btstack_cmd("bt_page " TARGET_STR);
    CHECK(s_hci_n == 1 && is_create_connection(0), "only Create Connection is sent");
    complete_page();
    CHECK(s_hci_n == 1, "nothing is restored");

    printf("[-] no Connection Complete\n");
    reset_hci();
    execute_btstack_cmd("bt_page " TARGET_STR " " SPOOF_STR);
    CHECK(s_page_timer.armed && s_page_timer.timeout == BT_PAGE_TIMEOUT_MS, "the page timer runs");
    s_page_timer.process(&s_page_timer);
    CHECK(s_hci_n == 3 && is_bcm_write(2, LOCAL) && !s_page_active, "it ends the page and restores the address");

    printf("[-] the spoof command is not sent\n");
    reset_hci();
    s_hci_send_result = 1;
    execute_btstack_cmd("bt_page " TARGET_STR " " SPOOF_STR);
    s_hci_send_result = 0;
    CHECK(!s_page_active && !s_page_spoofed && !s_page_timer.armed, "the page is dropped");
    execute_btstack_cmd("bt_page " TARGET_STR);
    CHECK(s_hci_n == 1 && is_create_connection(0), "the next page is not busy");
    complete_page();

    printf("[-] bt_bd_addr.conf\n");
    static const uint8_t CONF[6] = {0xB8, 0x27, 0xEB, 0x01, 0x02, 0x03};
    bd_addr_t got = {0};
    unlink(BT_BD_ADDR_FILE);
    CHECK(!bt_bd_addr_conf_read(got), "no file: no address");
    const char *bad[] = {"", "\n", "b8:27:eb:01:02\n", "b8:27:eb:01:02:03:04\n", "00:00:00:00:00:00\n",
                         "not an address\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        FILE *f = fopen(BT_BD_ADDR_FILE, "w");
        fputs(bad[i], f);
        fclose(f);
        CHECK(!bt_bd_addr_conf_read(got), "not used: \"%.*s\"", (int)strcspn(bad[i], "\n"), bad[i]);
    }
    FILE *cf = fopen(BT_BD_ADDR_FILE, "w");
    fputs("b8:27:eb:01:02:03\n", cf);
    fclose(cf);
    CHECK(bt_bd_addr_conf_read(got) && memcmp(got, CONF, 6) == 0, "b8:27:eb:01:02:03 is read");

    uint8_t cmd[64];
    bd_addr_t conf;
    memcpy(conf, CONF, 6);
    const uint16_t bcm[] = {BLUETOOTH_COMPANY_ID_BROADCOM_CORPORATION, BLUETOOTH_COMPANY_ID_CYPRESS_SEMICONDUCTOR,
                            BLUETOOTH_COMPANY_ID_INFINEON_TECHNOLOGIES_AG};
    for (size_t i = 0; i < sizeof(bcm) / sizeof(bcm[0]); i++) {
        s_fake_manufacturer = bcm[i];
        memset(cmd, 0xEE, sizeof(cmd));
        bt_bd_addr_set_command(conf, cmd);
        bool ok = cmd[0] == 0x01 && cmd[1] == 0xFC && cmd[2] == 6;
        for (int k = 0; k < 6; k++) ok = ok && cmd[3 + k] == CONF[5 - k];
        CHECK(ok, "manufacturer 0x%04x: Write_BD_ADDR with the address in HCI order", bcm[i]);
    }
    s_fake_manufacturer = BLUETOOTH_COMPANY_ID_CAMBRIDGE_SILICON_RADIO;
    memset(cmd, 0xEE, sizeof(cmd));
    bt_bd_addr_set_command(conf, cmd);
    CHECK(cmd[0] == 0x00 && cmd[1] == 0xFC && cmd[2] == 25 && cmd[20] == CONF[3] && cmd[27] == CONF[0],
          "CSR: the BCCMD write");
    s_fake_manufacturer = 0x005D; /* Realtek */
    memset(cmd, 0xEE, sizeof(cmd));
    bt_bd_addr_set_command(conf, cmd);
    CHECK(cmd[0] == 0x09 && cmd[1] == 0x10 && cmd[2] == 0, "another controller: Read_BD_ADDR instead");
    char logbuf[8192] = "";
    FILE *lf = fopen(LOG_FILE, "r");
    if (lf) { size_t n = fread(logbuf, 1, sizeof(logbuf) - 1, lf); logbuf[n] = '\0'; fclose(lf); }
    CHECK(strstr(logbuf, "manufacturer 0x005d) cannot change its address") != NULL, "and the log says so");
    unlink(BT_BD_ADDR_FILE);

    if (s_fail) {
        printf("[-] test_bt_page_bdaddr: FAILED\n");
        return 1;
    }
    printf("[-] test_bt_page_bdaddr: all checks passed\n");
    return 0;
}

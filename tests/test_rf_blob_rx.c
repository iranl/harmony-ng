/* The Hub's side of a blob from a remote (rf_blob.c): a learned IR code, chunk by chunk, with
 * its END checked by size, CRC-32 and SHA-256, a resumed START, a repeated END and a stray END
 * after a hub_rf restart, which must not count as received. */
#include "rf_blob.h"
#include "rf_proto.h"
#include "rf_state.h"
#include "sha256.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

volatile bool g_running = true;
uint8_t g_tx_seq;
__thread int g_ack_status;
__thread uint8_t g_ack_payload[25];

static rf_frame_t s_last_ack;
static int s_acks;
static char s_received[256];
static int s_received_n;

bool is_ota_busy(void) { return false; }
static bool s_plugin_busy;
bool rf_plugin_busy(void) { return s_plugin_busy; } /* rf_plugin.c's: a plugin package being sent */
int rf_set_power_mode(uint8_t mode) { (void)mode; return 0; }
int rf_send_frame(rf_frame_t *frame) {
    s_last_ack = *frame;
    s_acks++;
    return 0;
}
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) { (void)frame; (void)timeout_ms; return -1; }
bool rf_send_windowed(FILE *f, uint8_t slot, uint32_t start, uint32_t tot_chunks, uint32_t tot_bytes,
                      void (*progress)(uint32_t, uint32_t, uint32_t), const char *label, char *err, size_t err_sz) {
    (void)f; (void)slot; (void)start; (void)tot_chunks; (void)tot_bytes; (void)progress; (void)label; (void)err; (void)err_sz;
    return false;
}
void rf_ir_learned_received(uint8_t slot, const uint8_t *code, size_t len) {
    (void)slot;
    assert(len < sizeof(s_received));
    memcpy(s_received, code, len);
    s_received[len] = '\0';
    s_received_n++;
}

static uint8_t ack_status(void) { return s_last_ack.payload[1]; }

static void start(uint8_t slot, const char *code) {
    uint8_t p[25] = { 0 };
    uint32_t len = (uint32_t)strlen(code), crc = rf_crc32((const uint8_t *)code, len);
    p[0] = RF_BLOB_KIND_IR_LEARNED;
    p[1] = RF_BLOB_FMT_RAW;
    for (int i = 0; i < 4; i++) {
        p[2 + i] = (uint8_t)(len >> (8 * i));
        p[6 + i] = (uint8_t)(crc >> (8 * i));
    }
    rf_blob_handle_frame(slot, RF_MSG_BLOB_START, 1, RF_FLAG_ACK_REQ, p);
}

static void chunk(uint8_t slot, const char *code, uint32_t c) {
    uint8_t p[25] = { 0 };
    size_t len = strlen(code), off = (size_t)c * RF_BLOB_CHUNK_BYTES;
    size_t k = off >= len ? RF_BLOB_CHUNK_BYTES : len - off < RF_BLOB_CHUNK_BYTES ? len - off : RF_BLOB_CHUNK_BYTES;
    p[0] = (uint8_t)c;
    p[1] = (uint8_t)(c >> 8);
    p[2] = (uint8_t)k;
    if (off < len) memcpy(&p[3], code + off, k); /* past the end: zeros */
    rf_blob_handle_frame(slot, RF_MSG_BLOB_CHUNK, 2, RF_FLAG_ACK_REQ, p);
}

static void end(uint8_t slot, const char *code) {
    uint8_t p[25] = { 0 }, digest[32];
    sha256_hash((const uint8_t *)code, strlen(code), digest);
    p[0] = 1;
    memcpy(&p[1], digest, 20);
    rf_blob_handle_frame(slot, RF_MSG_BLOB_END, 3, RF_FLAG_ACK_REQ, p);
}

int main(void) {
    const char *code = "F9470P0156S00AAP0016S0016P0016S0041P0016S0016P0016S0041P0016S05DC";
    uint32_t chunks = (uint32_t)((strlen(code) + RF_BLOB_CHUNK_BYTES - 1) / RF_BLOB_CHUNK_BYTES);

    /* a stray END with nothing received in this run (hub_rf restarted mid-transfer) is no success */
    end(2, code);
    assert(ack_status() != RF_BLOB_OK && s_received_n == 0);
    printf("  ok  a stray END after a restart is not acknowledged as received\n");

    /* a whole code, with the first chunk sent twice */
    start(2, code);
    assert(ack_status() == RF_BLOB_OK);
    chunk(2, code, 0);
    chunk(2, code, 0);
    assert(ack_status() == RF_BLOB_OK && s_last_ack.payload[2] == 1);
    /* the START again (its ACK was lost): the same blob resumes at the first chunk missing */
    start(2, code);
    assert(ack_status() == RF_BLOB_OK && s_last_ack.payload[2] == 1);
    for (uint32_t c = 1; c < chunks; c++) chunk(2, code, c);
    end(2, code);
    assert(ack_status() == RF_BLOB_OK && s_received_n == 1 && strcmp(s_received, code) == 0);
    printf("  ok  a learned code arrives whole, with a repeated chunk and a resumed START\n");

    /* the END again (its ACK was lost): the same answer, the code not handed on twice */
    end(2, code);
    assert(ack_status() == RF_BLOB_OK && s_received_n == 1);
    printf("  ok  a repeated END gets the same answer once more\n");

    /* a damaged chunk: the digest refuses it, and nothing reaches the inbox */
    start(3, code);
    for (uint32_t c = 0; c < chunks; c++) chunk(3, code, c);
    {
        uint8_t p[25] = { 0 };
        p[0] = 0;
        p[2] = RF_BLOB_CHUNK_BYTES;
        memcpy(&p[3], code, RF_BLOB_CHUNK_BYTES);
        p[3] ^= 0x01;
        rf_blob_handle_frame(3, RF_MSG_BLOB_CHUNK, 4, RF_FLAG_ACK_REQ, p);
    }
    end(3, code);
    assert(ack_status() == RF_BLOB_BAD_DIGEST && s_received_n == 1);
    end(3, code);
    assert(ack_status() == RF_BLOB_BAD_DIGEST);
    printf("  ok  a damaged code is refused, also on a repeated END\n");

    /* an END before every chunk is in: refused */
    start(4, code);
    chunk(4, code, 0);
    end(4, code);
    assert(ack_status() == RF_BLOB_BAD_DIGEST && s_received_n == 1);
    printf("  ok  an END with chunks missing is refused\n");

    /* a chunk past the end, and other kinds, are refused */
    start(5, code);
    chunk(5, code, chunks);
    assert(ack_status() != RF_BLOB_OK);
    {
        uint8_t p[25] = { 0 };
        p[0] = 0x7E;
        p[2] = 10;
        rf_blob_handle_frame(5, RF_MSG_BLOB_START, 5, RF_FLAG_ACK_REQ, p);
        assert(ack_status() == RF_BLOB_BAD_KIND);
    }
    printf("  ok  a chunk past the end and an unknown kind are refused\n");

    /* the remote takes one blob at a time: while a plugin package is sent (rf_plugin.c), an IR
     * blob does not start, and no frame goes out */
    {
        static const uint8_t cfg[] = "HIRC";
        char err[96] = "";
        int sent = s_acks;
        s_plugin_busy = true;
        rf_blob_result_t r = rf_blob_send_buf(cfg, sizeof(cfg), 1, RF_BLOB_KIND_IR_CONFIG, RF_BLOB_FMT_RAW, "test",
                                              NULL, err, sizeof(err));
        s_plugin_busy = false;
        assert(r == RF_BLOB_LOCAL && strstr(err, "plugin") && s_acks == sent && !rf_blob_busy());
    }
    printf("  ok  no IR blob while a plugin package is sent\n");

    printf("[+] test_rf_blob_rx: learned codes from a remote, resume, repeat, stray END, damage\n");
    return 0;
}

#ifndef HARMONY_WS_SERVER_H
#define HARMONY_WS_SERVER_H

#include <stddef.h>
#include <stdint.h>

#define WS_MAX_CLIENTS 16
/* Keepalive: a ping after this many seconds without a frame from the client, and the client is
 * dropped when nothing (pong or other) arrives within the timeout. Overridable at compile time
 * (the test harness uses -DWS_PING_INTERVAL_S=2 -DWS_PONG_TIMEOUT_S=1). */
#ifndef WS_PING_INTERVAL_S
#define WS_PING_INTERVAL_S 30
#endif
#ifndef WS_PONG_TIMEOUT_S
#define WS_PONG_TIMEOUT_S 10
#endif
#define WS_OP_TEXT   0x01
#define WS_OP_BINARY 0x02
#define WS_OP_CLOSE  0x08
#define WS_OP_PING   0x09
#define WS_OP_PONG   0x0A

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize WebSocket client tracking */
int ws_server_init(void);

/* Check if HTTP request headers contain a WebSocket Upgrade request */
int ws_is_upgrade_req(const char *http_req);

/*
 * Complete RFC 6455 handshake: computes Sec-WebSocket-Accept and sends 101 Switching Protocols.
 * Registers client_fd for broadcasts only after the 101 went out, with its final role (enum
 * http_role) and legacy flag (1 = port 8088 Logitech client): from then on the main loop owns
 * the socket and the caller must not touch it.
 * Returns 0 on success, negative on error (bad request, all WS_MAX_CLIENTS slots taken: a 503 is
 * sent, or send failure); the socket is then not registered and the caller closes it.
 */
int ws_handle_upgrade(int client_fd, const char *http_req, int role, int legacy);
/* The same for a port 8089 client, with the credential the role was given for (opaque here, at
 * most WS_CRED_MAX - 1 bytes) and the auth generation read before that check:
 * ws_recheck_clients() checks the client again whenever the generation moves. */
#define WS_CRED_MAX 160
int ws_handle_upgrade_cred(int client_fd, const char *http_req, int role, const char *cred, unsigned int auth_gen);
/* The same with WS_FLAG_* bits kept with the client */
#define WS_FLAG_ADMIN_TOKEN 1 /* upgraded with an admin token (session or access token) while
                               * authentication was on: may be the Home Assistant bridge and send
                               * frames of up to 65535 bytes (docs/API.md 12.1) */
int ws_handle_upgrade_cred_flags(int client_fd, const char *http_req, int role, const char *cred,
                                 unsigned int auth_gen, int flags);
/* The WS_FLAG_* bits of the client on client_fd (0 when none or not a client) */
int ws_client_flags(int client_fd);
/* A keepalive period of its own for the client of generation gen (only a shorter one than
 * WS_PING_INTERVAL_S counts; 0: the default) */
void ws_set_client_ping_interval(int client_fd, unsigned int gen, int secs);
/* Closes the client of generation gen with a close frame carrying code (as the recheck does) */
void ws_close_client(int client_fd, unsigned int gen, int code);
/* Status code of the close frame sent to a client whose credential ended (RFC 6455 1008,
 * policy violation) */
#define WS_CLOSE_POLICY 1008
/* Main loop only. Checks again the clients upgraded with a credential (ws_handle_upgrade_cred)
 * that were last checked against another generation than auth_gen, or all of them with force:
 * roles_of(creds, n, roles) gives the role each credential has now (one call for the whole pass,
 * so the account and token files are read once). A client whose credential ended (role 0)
 * gets a close frame (WS_CLOSE_POLICY) and is closed; a lower role replaces the stored one; a
 * higher one is not taken over. Returns the number of clients closed. */
int ws_recheck_clients(unsigned int auth_gen, int force,
                       void (*roles_of)(const char *const *creds, int n, int *roles));
#ifdef TEST_HARNESS
int ws_test_creds_left(void);
/* called by a sender between the look-up of its client and the queueing (tests: a client that
 * goes, and a new one that takes its fd number, right there) */
extern void (*ws_test_after_lookup)(int client_fd);
#endif
/* Main loop: use(cred) with a copy of the credential the client upgraded with (wiped after);
 * nothing for a client without one */
void ws_client_use_cred(int client_fd, void (*use)(const char *cred));
/* Generation of the client on client_fd, 0 when none (see ws_server.c) */
unsigned int ws_client_gen(int client_fd);

/* Send a text frame to a specific client. It never waits: what the socket does not take at once
 * is queued and sent on by ws_server_tick(). Returns -1 when client_fd is not a client or the
 * client does not keep up (queue over its limit or older than a few seconds): drop it. */
int ws_send_text(int client_fd, const char *text);
/* As ws_send_text, only while the client with generation gen (ws_client_gen) holds client_fd:
 * the check and the queueing are one step, so a client that took the fd number since gets nothing */
int ws_send_text_gen(int client_fd, unsigned int gen, const char *text);

/* Broadcast a text frame to all active WebSocket clients */
void ws_broadcast_text(const char *text);

/*
 * Non-blocking read and unmask of an incoming WebSocket frame (main loop only). Takes the bytes
 * that are there and keeps a partial frame for the next call.
 * Returns the payload length (0 for an empty frame such as a pong), WS_READ_AGAIN when the frame
 * is not complete yet or there was nothing to read (keep the client), -1 on error, when the
 * peer closed the connection, or for a frame longer than max_len - 1.
 */
#define WS_READ_AGAIN (-2)
int ws_read_frame(int client_fd, char *out_buf, size_t max_len, int *out_opcode);

/* Retrieve active client socket descriptors for event loop polling */
int ws_get_clients(int *out_fds, size_t max_count);
/* Clients that upgraded since the last call and have not received their snapshot yet: they are
 * excluded from broadcasts until taken here (main loop). A client with a credential that was not
 * checked against auth_gen (the generation of the last ws_recheck_clients() pass) is left pending
 * until a pass checked it. Returns the count. */
int ws_take_pending_clients(int *out_fds, size_t max_count, unsigned int auth_gen);
/* Legacy (Logitech protocol, port 8088) clients share the table but never receive the 8089
 * broadcasts; hbus_server.c talks to them. */
int ws_is_client_legacy(int client_fd);
/* Text frame to every legacy client */
void ws_broadcast_legacy_text(const char *text);
/* Close and remove every legacy client (the setting was turned off) */
void ws_close_legacy_clients(void);
/* SHA-1 of a buffer (the handshake's engine), for the SSDP UUID */
void ws_sha1(const uint8_t *data, size_t len, uint8_t digest[20]);
/* Keepalive, main loop once per iteration: pings idle clients, drops the ones that did not
 * answer. Returns the number of clients dropped. */
int ws_server_tick(void);
/* Send a ping frame (the client answers with a pong, which ws_read_frame counts as traffic) */
int ws_send_ping(int client_fd);

/* Answer a ping with a pong that holds the ping's data (RFC 6455 5.5.3): a client that looks for its
 * own data in the pong takes any other one for no answer */
int ws_send_pong(int client_fd, const char *data, size_t len);

/* Remove client upon disconnect */
void ws_remove_client(int client_fd);

/* Role of the token the client upgraded with (values of enum http_role: 0 none, 1 user,
 * 2 admin), recorded at the upgrade. Unknown fds have no rights (0). A client upgraded while
 * authentication is off gets admin from http_auth like every request. */
int ws_get_client_role(int client_fd);
/* 1 while client_fd is a connected WebSocket client */
int ws_is_client(int client_fd);

/* Close all connected clients */
void ws_close_all(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_WS_SERVER_H */

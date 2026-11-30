/*
 * hci_transport_linux.c - Standalone BTstack Linux HCI Socket Transport
 *
 * Directly interfaces with Linux kernel Bluetooth subsystem via AF_BLUETOOTH / BTPROTO_HCI.
 * Self-contained without requiring libbluetooth-dev or BlueZ headers.
 */

#define BTSTACK_FILE__ "hci_transport_linux.c"

#include "hci_transport_linux.h"

#include "btstack_bool.h"
#include "btstack_config.h"
#include "btstack_debug.h"
#include "btstack_run_loop.h"
#include "hci_transport.h"
#include "hci.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif

#ifndef BTPROTO_HCI
#define BTPROTO_HCI 1
#endif

#ifndef HCI_CHANNEL_RAW
#define HCI_CHANNEL_RAW 0
#endif

#ifndef HCI_CHANNEL_USER
#define HCI_CHANNEL_USER 1
#endif

#ifndef SOL_HCI
#define SOL_HCI 0
#endif

#ifndef HCI_FILTER
#define HCI_FILTER 2
#endif

#ifndef HCIDEVUP
#define HCIDEVUP _IOW('H', 201, int)
#endif

#ifndef HCIDEVDOWN
#define HCIDEVDOWN _IOW('H', 202, int)
#endif

#ifndef HCISETRAW
#define HCISETRAW _IOW('H', 220, int)
#endif

#define HCI_COMMAND_PKT 0x01
#define HCI_ACLDATA_PKT 0x02
#define HCI_SCODATA_PKT 0x03
#define HCI_EVENT_PKT   0x04

struct sockaddr_hci {
    unsigned short hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

struct hci_filter {
    uint32_t type_mask;
    uint32_t event_mask[2];
    uint16_t opcode;
};

#if !defined(HCI_OUTGOING_PRE_BUFFER_SIZE) || (HCI_OUTGOING_PRE_BUFFER_SIZE == 0)
#error HCI_OUTGOING_PRE_BUFFER_SIZE not defined.
#endif

static void (*hci_transport_linux_packet_handler)(uint8_t packet_type, uint8_t *packet, uint16_t size) = NULL;

static btstack_data_source_t hci_transport_linux_data_source;
static uint8_t hci_packet_with_pre_buffer[HCI_INCOMING_PRE_BUFFER_SIZE + HCI_INCOMING_PACKET_BUFFER_SIZE + 1];
static uint8_t * hci_packet = &hci_packet_with_pre_buffer[HCI_INCOMING_PRE_BUFFER_SIZE];
static int hci_socket = -1;

static const hci_transport_config_linux_t * hci_transport_config_linux;

extern void log_msg(const char *msg);

static void hci_transport_linux_process_read(btstack_data_source_t * ds) {
    UNUSED(ds);
    int bytes_read = read(hci_socket, hci_packet, HCI_INCOMING_PACKET_BUFFER_SIZE);
    if (bytes_read < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            fprintf(stderr, "[hci_transport_linux] Read error: %s (errno=%d)\n", strerror(errno), errno);
            /* A removed hci0 reaches read() once as EPIPE (sk_err); writes then get EBADFD */
            if (errno == EPIPE || errno == EBADFD || errno == ENODEV || errno == EBADF) {
                fprintf(stderr, "[hci_transport_linux] Fatal HCI device loss, exiting\n");
                log_msg("FATAL: HCI device lost on read, exiting");
                exit(1);
            }
        }
        return;
    }
    if (bytes_read > 1) {

        if (hci_transport_linux_packet_handler) {
            hci_transport_linux_packet_handler(hci_packet[0], &hci_packet[1], (uint16_t)(bytes_read - 1));
        }
    }
}

static void hci_transport_linux_process(btstack_data_source_t *ds, btstack_data_source_callback_type_t callback_type) {
    switch (callback_type) {
        case DATA_SOURCE_CALLBACK_READ:
            hci_transport_linux_process_read(ds);
            break;
        default:
            break;
    }
}

static void hci_transport_linux_init(const void *transport_config) {
    btstack_assert(transport_config != NULL);
    hci_transport_config_linux = (const hci_transport_config_linux_t *) transport_config;
    btstack_assert(hci_transport_config_linux->type == HCI_TRANSPORT_CONFIG_LINUX);
    log_info("Using device id %u", (unsigned int)hci_transport_config_linux->device_id);
}

static int hci_transport_linux_open(void) {
    struct sockaddr_hci addr;
    struct hci_filter flt;

    int bound = 0;
    int is_user_channel = 0;
    struct utsname u;
    int is_linux_2_6 = 0;
    if (uname(&u) == 0 && strncmp(u.release, "2.6.", 4) == 0) {
        is_linux_2_6 = 1;
    }
    for (int retry = 0; retry < 15; retry++) {
        hci_socket = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
        if (hci_socket < 0) {
            fprintf(stderr, "[hci_transport_linux] Failed to create HCI socket: %s\n", strerror(errno));
            sleep(1);
            continue;
        }

        fcntl(hci_socket, F_SETFD, FD_CLOEXEC);
        fcntl(hci_socket, F_SETFL, fcntl(hci_socket, F_GETFL, 0) | O_NONBLOCK);

        // Try HCI_CHANNEL_USER first (exclusive access without kernel L2CAP/ACL interference).
        // The kernel requires the device to be down before bind().
        ioctl(hci_socket, HCIDEVDOWN, hci_transport_config_linux->device_id);

        memset(&addr, 0, sizeof(addr));
        addr.hci_family = AF_BLUETOOTH;
        addr.hci_dev = (unsigned short)hci_transport_config_linux->device_id;
        addr.hci_channel = HCI_CHANNEL_USER;

        if (bind(hci_socket, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            bound = 1;
            is_user_channel = 1;
            break;
        }

        // Fallback to HCI_CHANNEL_RAW only on legacy kernels (e.g. Linux 2.6.31 where USER channel is unsupported).
        // On modern kernels (Linux 3.x+ / 6.x), keep retrying USER channel; RAW channel allows kernel
        // L2CAP/ACL to interfere with BTstack and causes dropped links.
        if (is_linux_2_6) {
            ioctl(hci_socket, HCIDEVUP, hci_transport_config_linux->device_id);
            addr.hci_channel = HCI_CHANNEL_RAW;

            if (bind(hci_socket, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
                bound = 1;
                is_user_channel = 0;
                break;
            }
        }

        /* the radio is still being set up at boot (rcS.local): one line, not one per second */
        if (retry == 0)
            fprintf(stderr, "[hci_transport_linux] Waiting up to 15 s for hci%u (%s)\n", addr.hci_dev,
                    strerror(errno));
        close(hci_socket);
        hci_socket = -1;
        if (retry < 14) sleep(1);
    }

    if (!bound) {
        fprintf(stderr, "[hci_transport_linux] Failed to bind HCI socket to hci%u: %s\n",
                (unsigned short)hci_transport_config_linux->device_id, strerror(errno));
        return -1;
    }

    if (is_user_channel) {
        char bmsg[128];
        snprintf(bmsg, sizeof(bmsg), "[hci_transport_linux] Bound socket to hci%u (USER channel - exclusive access)", addr.hci_dev);
        fprintf(stderr, "%s\n", bmsg);
        log_msg(bmsg);
    } else {
        fprintf(stderr, "[hci_transport_linux] Bound socket to hci%u (RAW channel)\n", addr.hci_dev);

        // Disable kernel L2CAP/ACL processing so kernel doesn't interfere or disconnect links. Linux
        // dropped HCISETRAW (3.x and later answer EOPNOTSUPP): only another error is worth a line.
        if (ioctl(hci_socket, HCISETRAW, 1) < 0) {
            if (errno != EOPNOTSUPP && errno != ENOTSUP && errno != ENOTTY && errno != EINVAL)
                fprintf(stderr, "[hci_transport_linux] ioctl HCISETRAW failed: %s\n", strerror(errno));
        } else {
            fprintf(stderr, "[hci_transport_linux] HCISETRAW enabled: kernel Bluetooth processing disabled\n");
            log_msg("[hci_transport_linux] HCISETRAW enabled: kernel Bluetooth processing disabled");
        }

        // Configure filter so kernel forwards incoming events and ACL data
        memset(&flt, 0, sizeof(flt));
        flt.type_mask = (1 << HCI_COMMAND_PKT) | (1 << HCI_ACLDATA_PKT) | (1 << HCI_EVENT_PKT);
        flt.event_mask[0] = 0xffffffff;
        flt.event_mask[1] = 0xffffffff;
        flt.opcode = 0;

        if (setsockopt(hci_socket, SOL_HCI, HCI_FILTER, &flt, sizeof(flt)) < 0) {
            fprintf(stderr, "[hci_transport_linux] Failed to set HCI_FILTER: %s\n", strerror(errno));
        } else {
            fprintf(stderr, "[hci_transport_linux] HCI_FILTER enabled successfully\n");
        }
    }

    btstack_run_loop_set_data_source_fd(&hci_transport_linux_data_source, hci_socket);
    btstack_run_loop_set_data_source_handler(&hci_transport_linux_data_source, &hci_transport_linux_process);
    btstack_run_loop_add_data_source(&hci_transport_linux_data_source);
    btstack_run_loop_enable_data_source_callbacks(&hci_transport_linux_data_source, DATA_SOURCE_CALLBACK_READ);

    fprintf(stderr, "[hci_transport_linux] HCI transport ready on fd %d\n", hci_socket);
    return 0;
}

static int hci_transport_linux_close(void) {
    btstack_run_loop_remove_data_source(&hci_transport_linux_data_source);
    if (hci_socket >= 0) {
        close(hci_socket);
        hci_socket = -1;
    }
    return 0;
}

static void hci_transport_linux_register_packet_handler(void (*handler)(uint8_t packet_type, uint8_t *packet, uint16_t size)) {
    hci_transport_linux_packet_handler = handler;
}

static int hci_transport_linux_send_packet(uint8_t packet_type, uint8_t * packet, int size) {
    uint8_t * buffer = &packet[-1];
    uint32_t  buffer_size = (uint32_t)size + 1;
    buffer[0] = packet_type;


    int written = write(hci_socket, buffer, buffer_size);
    if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(hci_socket, &wfds);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
        if (select(hci_socket + 1, NULL, &wfds, NULL, &tv) > 0) {
            written = write(hci_socket, buffer, buffer_size);
        }
    }
    if (written < 0) {
        fprintf(stderr, "[hci_transport_linux] Write failed (type=%u, len=%d): %s\n",
                packet_type, size, strerror(errno));
        if (errno == EPIPE || errno == EBADFD || errno == ENODEV || errno == EBADF) {
            fprintf(stderr, "[hci_transport_linux] Fatal HCI device loss on write, exiting\n");
            log_msg("FATAL: HCI device lost on write, exiting");
            exit(1);
        }
        return -1;
    }
    return 0;
}

static const hci_transport_t hci_transport_linux = {
    .name = "Linux Raw HCI",
    .init = &hci_transport_linux_init,
    .open = &hci_transport_linux_open,
    .close = &hci_transport_linux_close,
    .register_packet_handler = &hci_transport_linux_register_packet_handler,
    .send_packet = &hci_transport_linux_send_packet
};

const hci_transport_t * hci_transport_linux_instance(void) {
    return &hci_transport_linux;
}

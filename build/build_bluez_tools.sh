#!/bin/bash
# Build bccmd, hciattach and hciconfig from BlueZ 5.55 (the last release with bccmd) for the
# Linux 6.18 Hub system, as one multi-call MIPS binary "bluez" (it picks the tool by the name it
# runs under). The stock firmware's copies are linked against the stock root's uClibc 0.9.30,
# which the new system does not mount. Run in WSL/Linux.
#
#   bccmd      PSKEY load of the CSR8811 over BCSP (patches, BT address), buildname
#   hciattach  BCSP link set-up on the UART and the kernel's hci_uart line discipline
#   hciconfig  hci0 up/down
#
# Only what the Hub uses is built (build/kernel6/rc.sh, payload/scripts/init.sh, rcS.local):
# hciattach without the vendor init code (TI, ST, Atheros, Qualcomm, Intel, Broadcom: the CSR8811
# needs none of it) and bccmd with the hci and bcsp transports only (no usb, h4, 3wire). Those
# fail with a message instead. One binary shares the C library calls, lib/ and csr.c: about a
# third of the three separate ones.
#
# Output: $OUT_DIR (default build/output/kernel6/bin): bluez, and bccmd, hciattach, hciconfig as
# links to it (build/build_rootfs6.sh makes the same links in the image).
set -euo pipefail

BZ_VER=5.55
BZ_SHA256=8863717113c4897e2ad3271fc808ea245319e6fd95eed2e934fae8e0894e9b88
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
TC_ROOT=""
for t in "$REPO_ROOT/build/toolchains"/mips32--uclibc--stable-2026.08-1; do
    [ -d "$t/bin" ] && { TC_ROOT="$t"; break; }
done
TC="${TC_ROOT}/bin/mips-buildroot-linux-uclibc-"
WORK="${WORK:-$HOME/kbuild6/bluez}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/build/output/kernel6/bin}"
# against the toolchain's shared uClibc-ng, for the Linux 6.18 root file system
STATIC=""

[ -x "${TC}gcc" ] || { echo "Error: ${TC}gcc not found" >&2; exit 1; }
mkdir -p "$WORK" "$OUT_DIR"
cd "$WORK"
[ -f "bluez-$BZ_VER.tar.xz" ] || curl -fsSLO "https://www.kernel.org/pub/linux/bluetooth/bluez-$BZ_VER.tar.xz"
echo "$BZ_SHA256  bluez-$BZ_VER.tar.xz" | sha256sum -c --quiet -
rm -rf "bluez-$BZ_VER"
tar -xJf "bluez-$BZ_VER.tar.xz"
cd "bluez-$BZ_VER"

# <bluetooth/*.h> are lib/*.h; config.h holds what configure would define
mkdir -p inc/bluetooth
cp lib/*.h inc/bluetooth/
printf '#define VERSION "%s"\n#ifndef _GNU_SOURCE\n#define _GNU_SOURCE\n#endif\n' "$BZ_VER" > inc/config.h
# vendor init code and transports the Hub does not use (prototypes: tools/hciattach.h, csr.h)
cat > stubs.c <<'EOF'
#include <stdio.h>
#include <stdint.h>
#include <termios.h>
#include <bluetooth/bluetooth.h>
#include "tools/hciattach.h"
#include "tools/csr.h"

static int no_init(const char *what)
{
	fprintf(stderr, "%s: not built (Harmony Hub BlueZ build)\n", what);
	return -1;
}
int texas_init(int fd, int *speed, struct termios *ti) { return no_init("texas"); }
int texas_post(int fd, struct termios *ti) { return no_init("texas"); }
int texasalt_init(int fd, int speed, struct termios *ti) { return no_init("texasalt"); }
int stlc2500_init(int fd, bdaddr_t *bdaddr) { return no_init("stlc2500"); }
int bgb2xx_init(int dd, bdaddr_t *bdaddr) { return no_init("bgb2xx"); }
int ath3k_init(int fd, int speed, int init_speed, char *bdaddr, struct termios *ti)
{ return no_init("ath3k"); }
int ath3k_post(int fd, int pm) { return no_init("ath3k"); }
int qualcomm_init(int fd, int speed, struct termios *ti, const char *bdaddr)
{ return no_init("qualcomm"); }
int intel_init(int fd, int init_speed, int *speed, struct termios *ti) { return no_init("intel"); }
int bcm43xx_init(int fd, int def_speed, int speed, struct termios *ti, const char *bdaddr)
{ return no_init("bcm43xx"); }

#define NO_TRANSPORT(t) \
	int csr_open_##t(char *device) { fprintf(stderr, #t " transport not built\n"); return -1; } \
	int csr_read_##t(uint16_t varid, uint8_t *value, uint16_t length) { return -1; } \
	int csr_write_##t(uint16_t varid, uint8_t *value, uint16_t length) { return -1; } \
	void csr_close_##t(void) { }
NO_TRANSPORT(usb)
NO_TRANSPORT(h4)
NO_TRANSPORT(3wire)
EOF

# the multi-call entry: the tool named by argv[0] (a link), or by the first argument
cat > bluez.c <<'EOF'
#include <stdio.h>
#include <string.h>

int bccmd_main(int argc, char *argv[]);
int hciattach_main(int argc, char *argv[]);
int hciconfig_main(int argc, char *argv[]);

static const struct {
	const char *name;
	int (*main)(int, char **);
} tools[] = {
	{ "bccmd", bccmd_main },
	{ "hciattach", hciattach_main },
	{ "hciconfig", hciconfig_main },
};

int main(int argc, char *argv[])
{
	const char *name = strrchr(argv[0], '/');
	unsigned int i;

	name = name ? name + 1 : argv[0];
	if (strcmp(name, "bluez") == 0 && argc > 1) {
		argc--;
		argv++;
		name = argv[0];
	}
	for (i = 0; i < sizeof(tools) / sizeof(tools[0]); i++)
		if (strcmp(name, tools[i].name) == 0)
			return tools[i].main(argc, argv);
	fprintf(stderr, "Usage: bluez bccmd|hciattach|hciconfig [args] (or a link of that name)\n");
	return 1;
}
EOF

CFLAGS=(-Os $STATIC -Wno-format-truncation -ffunction-sections -fdata-sections -I. -Iinc -Ilib
    -include config.h)
mkdir -p obj
# each tool's main under its own name (-Dmain=...), the shared sources once
"${TC}gcc" "${CFLAGS[@]}" -Dmain=bccmd_main -c tools/bccmd.c -o obj/bccmd.o
"${TC}gcc" "${CFLAGS[@]}" -Dmain=hciattach_main -c tools/hciattach.c -o obj/hciattach.o
"${TC}gcc" "${CFLAGS[@]}" -Dmain=hciconfig_main -c tools/hciconfig.c -o obj/hciconfig.o
for f in bluez.c stubs.c tools/csr.c tools/csr_hci.c tools/csr_bcsp.c tools/ubcsp.c \
        lib/bluetooth.c lib/hci.c; do
    o="obj/$(basename "${f%.c}").o"
    "${TC}gcc" "${CFLAGS[@]}" -c "$f" -o "$o"
done
"${TC}gcc" -Os $STATIC -Wl,--gc-sections -o bluez obj/*.o
"${TC}strip" bluez

rm -f "$OUT_DIR/bluez" "$OUT_DIR/bccmd" "$OUT_DIR/hciattach" "$OUT_DIR/hciconfig"
cp bluez "$OUT_DIR/"
for t in bccmd hciattach hciconfig; do ln -s bluez "$OUT_DIR/$t"; done
ls -la "$OUT_DIR/bluez" "$OUT_DIR/bccmd" "$OUT_DIR/hciattach" "$OUT_DIR/hciconfig"

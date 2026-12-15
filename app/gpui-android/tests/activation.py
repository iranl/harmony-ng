"""Run the shipped activation script with fictional files in isolated RAM filesystems.

Requires a local Alpine Docker image. No mounts from the host, sockets, Hub,
device, owner key, cross-architecture binaries or reboot commands are used.
"""
from pathlib import Path
import subprocess

SOURCE = (Path(__file__).resolve().parents[1] / "handset/src/activate.sh").read_text()
CASES = ("success", "no-link", "symlink", "theme", "binary", "launcher", "digest", "syntax", "sync",
         "text", "text-missing", "text-partial", "text-rollback")
SCRIPT = r"""
set -eu
test "$IN_FIXTURE" = yes
test -d /data && test ! -e /data/busybox
test ! -e /etc/init.d/rcS.local
dest=/data/.hng-update
mkdir -p "$dest" /data/themes/mine /data/owner
echo private > /data/owner/key
echo custom > /data/themes/mine/keep
for name in colourful dark light; do
    mkdir -p "$dest/themes/$name"
    echo new > "$dest/themes/$name/icon"
    if [ "$name" != "light" ]; then
        mkdir -p "/data/themes/$name"
        echo old > "/data/themes/$name/icon"
    fi
done
for name in remote_watchdog.sh safe_reboot.sh factory_reset.sh init.sh dropbear dropbearkey scp remote_sync remote_ui; do
    echo "# new-$name" > "$dest/$name"
    if [ "$name" != "factory_reset.sh" ]; then echo "# old-$name" > "/data/$name"; fi
done
cp /bin/busybox /data/busybox
cp /bin/busybox "$dest/busybox"
case "$1" in
    text*)
        echo old-font > /data/remote_fonts_v1.bin
        echo new-font > "$dest/remote_fonts_v1.bin"
        if [ "$1" != text-missing ]; then echo new-tool > "$dest/remote_bidi_v1"; fi
        ;;
esac
echo '# old' > /etc/init.d/rcS.local
echo '# new' > "$dest/rcS.local"
if [ "$1" = "syntax" ]; then echo 'if [' > "$dest/rcS.local"; fi
if [ "$1" = "symlink" ]; then ln -s /data/owner/key /data/factory_reset.sh; fi
state() {
    cd /
    find data etc/init.d \( -path data/.hng-update -prune \) -o -type f -print | sort | xargs sha256sum
}
state > /data/.hng-update/before
cd "$dest"
sha256sum remote_ui remote_sync safe_reboot.sh themes/*/icon | sed 's!  !  /data/!' > hashes
sha256sum rcS.local | sed 's!  !  /etc/init.d/!' >> hashes
if [ "$1" = "digest" ]; then echo wrong > "$dest/remote_sync"; fi
if [ "$1" = "text-rollback" ]; then echo 'bad' > "$dest/remote_ui"; fi
cat > activate <<'ACTIVATION'
__BODY__
ACTIVATION
set +e
/bin/sh activate <hashes >messages 2>&1
rc=$?
set -e
if [ "$1" = "success" ] || [ "$1" = "text" ]; then
    if [ "$rc" != 0 ]; then cat messages; exit 1; fi
    test -f committed
    sha256sum -c hashes >/dev/null
    test "$(cat /data/remote_ui)" = "# new-remote_ui"
    test "$(cat previous/remote_ui)" = "# old-remote_ui"
    test "$(cat /etc/init.d/rcS.local)" = "# new"
    test ! -e /etc/init.d/.hng-rcS.old
    test -x /data/safe_reboot.sh
    if [ "$1" = text ]; then
        test "$(cat /data/remote_fonts_v1.bin)" = new-font
        test "$(stat -c %a /data/remote_fonts_v1.bin)" = 644
        test -x /data/remote_bidi_v1
        test "$(cat previous/remote_fonts_v1.bin)" = old-font
    fi
else
    test "$rc" != 0
    test ! -e committed
    state > "$dest/after"
    diff "$dest/before" "$dest/after"
    test ! -e /etc/init.d/.hng-rcS.new
    test ! -e /etc/init.d/.hng-rcS.old
fi
test "$(cat /data/themes/mine/keep)" = custom
test "$(cat /data/owner/key)" = private
echo "$1 passed"
"""


def run(case):
    inject = {
        "no-link": ('"$bb" ln /etc/init.d/rcS.local', 'exit 84\n"$bb" ln /etc/init.d/rcS.local'),
        "theme": ('    "$bb" mv "$name" "/data/$name"\ndone',
                  '    if [ "$name" = themes/dark ]; then exit 85; fi\n    "$bb" mv "$name" "/data/$name"\ndone'),
        "binary": ('for name in $files; do "$bb" mv -f', 'for name in $files; do if [ "$name" = scp ]; then exit 86; fi; "$bb" mv -f'),
        "text-partial": ('for name in $files; do "$bb" mv -f', 'for name in $files; do if [ "$name" = remote_bidi_v1 ]; then exit 89; fi; "$bb" mv -f'),
        "launcher": ('"$bb" mv -f /etc/init.d/.hng-rcS.new', 'exit 87\n"$bb" mv -f /etc/init.d/.hng-rcS.new'),
        "sync": ('"$bb" touch committed', 'exit 88\n"$bb" touch committed'),
    }
    source = SOURCE
    if case in inject:
        before, after = inject[case]
        assert source.count(before) == 1
        source = source.replace(before, after)
    subprocess.run(["docker", "run", "--rm", "-i", "--network", "none", "--pull=never",
                    "--read-only", "--tmpfs", "/data:rw,exec,size=25m",
                    "--tmpfs", "/etc/init.d:rw,size=2m", "-e", "IN_FIXTURE=yes",
                    "alpine:latest", "sh", "-s", "--", case],
                   input=SCRIPT.replace("__BODY__", source).encode(), check=True, timeout=45)


if __name__ == "__main__":
    for case in CASES:
        run(case)

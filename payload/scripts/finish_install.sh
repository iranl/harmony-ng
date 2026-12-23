#!/bin/sh
# Puts the files of an update in place together, so that the Hub never starts new and old programs
# side by side (issue #917). update.sh, and build/deploy_hub.py from a PC, write every new file as
# <file>.new, then the list LIST, then run this script; init.sh runs it before it starts anything,
# for a switch that was cut.
#   LIST: one line "<md5> <file>" per file, then "end". It exists only once every new file is
#   whole on flash, so the switch can always be finished: a file is either still <file>.new or
#   already in place. The init.sh on flash must know this script whenever the files are mixed:
#   update.sh lists it last (the installed one knows it), deploy_hub.py right after this script,
#   before any program (the installed one may be older; the new one knows it).
# Nothing is renamed when the list is damaged or a file is neither: the new files are dropped.
# Without a list, the new files of an update that was cut before its switch are dropped.
# update_trial.sh puts the previous programs and settings back the same way.
# Exit code: 0 the switch is finished, 1 nothing was put in place, 2 a file could not be renamed
# or the list not removed (the list stays: the next start tries again, and goes back or starts no
# service when a file still waits: update_trial.sh, init.sh).
LIST=/data/harmony/install_switch
LOCK=/tmp/ota_update.lock

drop_new() {
  rm -f /data/harmony/*.new /data/harmony/bin/*.new /data/harmony/lib/*.new /data/harmony/config/*.new \
        /etc/init.d/rcS.local.new /cache/bin/*.new /cache/icons.tar.gz.new 2>/dev/null
}

file_md5() {
  md5sum "$1" 2>/dev/null | cut -d' ' -f1
}

# <file>.new is there and whole, or <file> is already the new one
in_place_or_new() {
  if [ -f "$2.new" ]; then
    [ "$(file_md5 "$2.new")" = "$1" ]
  else
    [ "$(file_md5 "$2")" = "$1" ]
  fi
}

flush() {
  /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true
}

if [ ! -f "$LIST" ]; then
  # not under a running update, which writes them now
  _pid=$(cat "$LOCK/pid" 2>/dev/null)
  [ -n "$_pid" ] && [ -d "/proc/$_pid" ] || drop_new
  exit 1
fi

# no md5sum: nothing can be checked, so nothing is dropped either
[ -n "$(file_md5 "$LIST")" ] || exit 2

_ok=0
if [ "$(sed -n '$p' "$LIST")" = end ]; then
  _ok=1
  while read -r _md5 _file; do
    [ "$_md5" = end ] && break
    in_place_or_new "$_md5" "$_file" || { _ok=0; break; }
  done < "$LIST"
fi
if [ "$_ok" != 1 ]; then
  echo "[-] The list of the update's new files is damaged, or one of them is: they are dropped."
  rm -f "$LIST"
  drop_new
  exit 1
fi

_failed=0
while read -r _md5 _file; do
  [ "$_md5" = end ] && break
  [ -f "$_file.new" ] || continue
  mv -f "$_file.new" "$_file" || _failed=1
done < "$LIST"
flush
[ "$_failed" = 0 ] && rm -f "$LIST" 2>/dev/null
[ -e "$LIST" ] && exit 2
exit 0

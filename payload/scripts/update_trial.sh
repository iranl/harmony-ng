#!/bin/sh
# An installed update is on trial until its programs have worked for a while; when they do not, the
# Hub goes back to the previous ones by itself (roadmap 6.1). Nothing here needs hub_daemon.
#   keep VERSION PENDING  update.sh, right before the switch: the installed files that change stay on
#                         flash under a second name (a hard link: no room needed). PENDING: its list
#                         of new files. Not 0: this update cannot go back.
#   active                0 while an update is on trial
#   start                 update.sh, right before it restarts the services
#   boot                  rcS.local, before anything of the update runs
#   watch                 in the background, started by the two above: ends the trial
# The trial ends well once hub_daemon and, when they worked before the update, hub_rf and
# hub_btstack have been up for GOOD seconds without a restart. LIMIT seconds after the start without
# that, or at the start after BOOTS starts without it, the previous programs and settings come back.
# They take their place as the files of an update do (finish_install.sh), so a cut is finished at the
# next start. What came back is not on trial itself: the Hub never goes back and forth.
#
# PREV, readable by root only (the settings hold passwords and keys), there only during a trial:
#   list              "<old md5> <new md5> <file>" for each program and script, then "end"
#   settings          "<md5> <file>" for each file of settings, then "end": copied before the new
#                     programs first run, as they may rewrite them
#   files/<path>      the previous files
#   version, prev_version, prev_installed_build, services, boots
#   back              going back has begun: the reason
PREV=/data/harmony/update_prev
ROLLED_BACK=/data/harmony/update_rolled_back
SWITCH_LIST=/data/harmony/install_switch
LOG=/tmp/harmony-init.log
WATCH_PID=/tmp/update_trial.pid
GOOD=${UPDATE_TRIAL_GOOD_SECS:-120}
LIMIT=${UPDATE_TRIAL_LIMIT_SECS:-600}
POLL=${UPDATE_TRIAL_POLL_SECS:-10}
BOOTS=3

BB=busybox
[ -x /cache/bin/busybox ] && BB=/cache/bin/busybox

say() {
  echo "$(date) update trial: $*" >> "$LOG"
}

file_md5() {
  md5sum "$1" 2>/dev/null | cut -d' ' -f1
}

uptime_secs() {
  cut -d. -f1 /proc/uptime
}

flush() {
  /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true
}

# whole FILE: a list written to its end
whole() {
  [ "$(sed -n '$p' "$1" 2>/dev/null)" = end ]
}

# The list first: without it the rest is nothing, and the next start removes it
drop() {
  rm -f "$PREV/list" 2>/dev/null
  rm -rf "$PREV" 2>/dev/null
}

# --- the services ---

# up NAME: prints the pid of the installed program NAME when it runs and answers (hub_btstack only
# has to run)
up() {
  for _p in $(pidof "$1" 2>/dev/null); do
    # -ef: see link_kept in update.sh
    # shellcheck disable=SC3013
    [ "/proc/$_p/exe" -ef "/data/harmony/bin/$1" ] || continue
    case "$1" in
      hub_daemon) $BB wget -q -T 5 -O - http://127.0.0.1:8089/health 2>/dev/null | grep -q '"hub_daemon"' || return 1 ;;
      hub_rf) $BB wget -q -T 5 -O - http://127.0.0.1:8092/ 2>/dev/null | grep -q '"ok"' || return 1 ;;
    esac
    echo "$_p"
    return 0
  done
  return 1
}

# all_up: sets _pids, the pids of the services on trial, or _down, the first one that is not up
all_up() {
  _pids=""
  _down=""
  for _s in $(cat "$PREV/services"); do
    case "$_s" in
      hub_rf) [ -f /data/harmony/rf_disabled.conf ] && continue ;;
      hub_btstack) [ -f /data/harmony/bt_disabled.conf ] && continue ;;
    esac
    _pid=$(up "$_s") || { _down=$_s; return 1; }
    _pids="$_pids $_pid"
  done
}

# As safe_reboot.sh, when the init.sh of the update does not stop them itself
stop_services() {
  sh /data/harmony/init.sh stop > /dev/null 2>&1 < /dev/null &
  _stop=$!
  _n=0
  while kill -0 "$_stop" 2>/dev/null && [ $_n -lt 60 ]; do
    sleep 1
    _n=$((_n + 1))
  done
  kill -9 "$_stop" 2>/dev/null
  touch /tmp/harmony_stop
  for _p in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); do
    kill -9 "$_p" 2>/dev/null
  done
  rm -f /tmp/harmony_supervisors.pid
  killall -9 hub_rf hub_btstack hub_daemon hub_usbwifi 2>/dev/null
}

# --- before the switch ---

keep() {
  # the same version again (its kernel was not written): the programs from before it are kept already
  [ -f "$PREV/list" ] && [ "$(cat "$PREV/version")" = "$1" ] && return 0
  drop
  mkdir -p "$PREV/files" && chmod 700 "$PREV" || return 1
  while read -r _md5 _file; do
    # not a link: the Linux 6.18 root file system sets its links again at each start
    [ -f "$_file.new" ] && [ -f "$_file" ] && [ ! -L "$_file" ] || continue
    mkdir -p "$PREV/files${_file%/*}" && ln "$_file" "$PREV/files$_file" &&
      echo "$(file_md5 "$_file") $_md5 $_file" >> "$PREV/list.new" || return 1
  done < "$2"
  [ -s "$PREV/list.new" ] || return 1
  _services=hub_daemon
  for _s in hub_rf hub_btstack; do
    up "$_s" > /dev/null && _services="$_services $_s"
  done
  if [ -f /data/harmony/installed_build ]; then
    cp /data/harmony/installed_build "$PREV/prev_installed_build" || return 1
  fi
  echo "$_services" > "$PREV/services" && echo "$1" > "$PREV/version" &&
    cat /data/harmony/VERSION > "$PREV/prev_version" && echo end >> "$PREV/list.new" || return 1
  flush
  mv -f "$PREV/list.new" "$PREV/list"
}

# --- the trial ---

# installed: which programs are in place, "new", "old" (the switch never began) or "other" (another
# install came since)
installed() {
  _new=1
  _old=1
  while read -r _was _md5 _file; do
    [ "$_was" = end ] && break
    _is=$(file_md5 "$_file")
    [ "$_is" = "$_md5" ] || _new=0
    [ "$_is" = "$_was" ] || _old=0
  done < "$PREV/list"
  if [ $_new = 1 ]; then echo new; elif [ $_old = 1 ]; then echo old; else echo other; fi
}

# active: 0 while an update is on trial or being undone. What is kept for anything else goes: the
# switch never began, or another install came since
active() {
  whole "$PREV/list" && { [ -f "$PREV/back" ] || [ "$(installed)" = new ]; } && return 0
  drop
  return 1
}

# Not kept: the package's files (its scripts are executable), what an update or a start writes itself
save_settings() {
  [ -f "$PREV/settings" ] && return 0
  rm -f "$PREV/settings.new"
  for _file in /data/harmony/* /data/harmony/config/*; do
    [ -f "$_file" ] && [ ! -L "$_file" ] && [ ! -x "$_file" ] || continue
    case "${_file##*/}" in
      cacert.pem|platform|VERSION|latest_version|remote_ui.version|installed_build|kernel_retry) continue ;;
      reboot_counter|install_switch|update_*|*.new|*.tmp|*.corrupt-*) continue ;;
    esac
    _md5=$(file_md5 "$_file")
    mkdir -p "$PREV/files${_file%/*}" && cp -p "$_file" "$PREV/files$_file" 2>/dev/null &&
      [ "$(file_md5 "$PREV/files$_file")" = "$_md5" ] && echo "$_md5 $_file" >> "$PREV/settings.new" || return 1
  done
  echo end >> "$PREV/settings.new" && whole "$PREV/settings.new" || return 1
  flush
  mv -f "$PREV/settings.new" "$PREV/settings"
}

# begin [boot]
begin() {
  # a switch that was cut comes first; one that cannot be finished now waits for the next start
  [ -f "$SWITCH_LIST" ] && sh /data/harmony/finish_install.sh >> "$LOG" 2>&1
  [ -f "$SWITCH_LIST" ] && return
  active || return 0
  if [ -f "$PREV/back" ]; then
    go_back
    return
  fi
  if ! save_settings; then
    say "no room to keep the settings: the Hub cannot go back to v$(cat "$PREV/prev_version") by itself"
    drop
    return
  fi
  if [ "$1" = boot ]; then
    _boots=$(cat "$PREV/boots" 2>/dev/null)
    if [ "${_boots:-0}" -ge $BOOTS ]; then
      go_back starts
      return
    fi
    echo $((${_boots:-0} + 1)) > "$PREV/boots"
    flush
  fi
  _pid=$(cat "$WATCH_PID" 2>/dev/null)
  [ -n "$_pid" ] && grep -q update_trial "/proc/$_pid/cmdline" 2>/dev/null && kill -9 "$_pid"
  sh /data/harmony/update_trial.sh watch > /dev/null 2>&1 < /dev/null &
  echo $! > "$WATCH_PID"
}

watch() {
  trap '' HUP
  _begin=$(uptime_secs)
  _good=$_begin
  _seen=""
  while [ -f "$PREV/list" ]; do
    sleep "$POLL"
    # the same version is installed again (its kernel was not written): judged after that
    _pid=$(cat /tmp/ota_update.lock/pid 2>/dev/null)
    [ -n "$_pid" ] && [ -d "/proc/$_pid" ] && continue
    _now=$(uptime_secs)
    if all_up && [ "$_pids" = "$_seen" ]; then
      [ $((_now - _good)) -ge "$GOOD" ] || continue
      say "v$(cat "$PREV/version") works"
      drop
    else
      _good=$_now
      _seen=$_pids
      [ $((_now - _begin)) -ge "$LIMIT" ] || continue
      active || return 0
      # (every service is up, but not the same process as before: one that keeps ending)
      _down=${_down:-restarts}
      echo "$_down" > "$PREV/back"
      stop_services
      go_back "$_down"
      rm -f /tmp/harmony_stop
      sh /data/harmony/init.sh start > /dev/null 2>&1 < /dev/null &
      return
    fi
  done
}

# --- going back ---

# previous_files: "<md5> <file>" for every file that comes back, init.sh last (update.sh switch_files)
previous_files() {
  sed 's/^\([^ ]*\) [^ ]* /\1 /' "$PREV/list" | grep -vE '^end$|/init\.sh$'
  grep -v '^end$' "$PREV/settings"
  sed 's/^\([^ ]*\) [^ ]* /\1 /' "$PREV/list" | grep '/init\.sh$'
  echo end
}

# put_back: every previous file beside its place under a second name (no room needed), then the switch
# of an update. 1: a previous file is damaged, 2: not finished, again at the next start.
put_back() {
  previous_files > "$SWITCH_LIST.new" && whole "$SWITCH_LIST.new" || return 2
  while read -r _md5 _file; do
    [ "$_md5" = end ] && break
    [ "$(file_md5 "$PREV/files$_file")" = "$_md5" ] || return 1
    rm -f "$_file.new"
    # back since a start that was cut: renaming a file over its own second name does nothing
    [ "$(file_md5 "$_file")" = "$_md5" ] && continue
    ln "$PREV/files$_file" "$_file.new" || return 2
  done < "$SWITCH_LIST.new"
  flush
  mv -f "$SWITCH_LIST.new" "$SWITCH_LIST" || return 2
  sh /data/harmony/finish_install.sh
}

# go_back [REASON]: with the services stopped
go_back() {
  _bad=$(cat "$PREV/version")
  _to=$(cat "$PREV/prev_version")
  [ -s "$PREV/back" ] || echo "$1" > "$PREV/back"
  say "v$_bad does not work ($(cat "$PREV/back")): going back to v$_to"
  put_back >> "$LOG" 2>&1
  case $? in
    0) ;;
    1) say "the previous programs are damaged: v$_bad stays"
       rm -f "$SWITCH_LIST.new"
       sh /data/harmony/finish_install.sh   # without a list: the new names go
       drop
       return ;;
    *) say "not every previous file could be put in place: again at the next start"
       return ;;
  esac
  for _file in /data/harmony/VERSION /data/harmony/remote_ui.version /etc/harmony_version; do
    echo "$_to" > "$_file.new" && mv -f "$_file.new" "$_file"
  done
  if [ -f "$PREV/prev_installed_build" ]; then
    cp "$PREV/prev_installed_build" /data/harmony/installed_build.new &&
      mv -f /data/harmony/installed_build.new /data/harmony/installed_build
  else
    rm -f /data/harmony/installed_build
  fi
  printf 'version=%s\nto=%s\nreason=%s\n' "$_bad" "$_to" "$(cat "$PREV/back")" > "$ROLLED_BACK.new" &&
    mv -f "$ROLLED_BACK.new" "$ROLLED_BACK"
  drop
  flush
  say "v$_to is back"
}

case "$1" in
  keep) keep "$2" "$3" || { drop; exit 1; } ;;
  active) active ;;
  start) begin ;;
  boot) begin boot ;;
  watch) watch ;;
  *) echo "usage: $0 keep VERSION PENDING | active | start | boot | watch" >&2; exit 2 ;;
esac

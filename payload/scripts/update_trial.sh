#!/bin/sh
# An installed update is on trial until its programs have worked for a while; when they do not, the
# Hub goes back to the previous ones by itself (roadmap 6.1). Nothing here needs hub_daemon.
#   keep VERSION PENDING  update.sh, right before the switch: the installed files that change stay on
#                         flash under a second name (a hard link: no room needed). PENDING: its list
#                         of new files. Not 0: this update cannot go back.
#   refuses [VERSION]     0, and why, when a trial does not let update.sh install VERSION now; without
#                         VERSION only while the Hub goes back
#   start                 update.sh, right before it restarts the services
#   boot                  rcS.local, before anything of the update runs
#   watch                 in the background, started by the two above: ends the trial
# The trial ends well once hub_daemon and, when they worked before the update, hub_rf and
# hub_btstack have been up for GOOD seconds without a restart. LIMIT seconds after the start without
# that, or at the start after three starts without it, the previous programs and settings come back.
# So they do at a start that cannot put every new file in place, before any service runs.
# They take their place as the files of an update do (finish_install.sh), so a cut is finished at the
# next start. What came back is not on trial itself: the Hub never goes back and forth.
#
# PREV, readable by root only (the settings hold passwords and keys), there only during a trial:
#   list              "<old md5> <new md5> <file>" for each program and script, then "end"
#   settings          "<md5> <file>" for each file of settings, then "end": copied before the new
#                     programs first run, as they may rewrite them
#   files/<path>      the previous files
#   version, prev_version, prev_installed_build, services
#   start.1 to start.3  the starts it has left. Each start removes one: that works on a full flash too
#   list.before, version.before  the ones of the version on trial, once another update takes over
#   room              keeps the room that going back needs, should the new version fill the flash
#   back              going back has begun: the reason (at first the list of the switch it undoes).
#                     With the list there, init.sh starts no service
PREV=/data/harmony/update_prev
ROLLED_BACK=/data/harmony/update_rolled_back
SWITCH_LIST=/data/harmony/install_switch
LOG=/tmp/harmony-init.log
WATCH_PID=/tmp/update_trial.pid
GOOD=${UPDATE_TRIAL_GOOD_SECS:-120}
LIMIT=${UPDATE_TRIAL_LIMIT_SECS:-600}
POLL=${UPDATE_TRIAL_POLL_SECS:-10}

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

# icons_back: the icon archive that update.sh left in RAM for the end of the trial goes back on flash,
# now that what was kept made room. A restart of the Hub has lost it.
icons_back() {
  [ -f /tmp/ota_icons.tar.gz ] || return 0
  # (an update.sh that does not know the command would start an update)
  grep -q '^  icons-back)' /data/harmony/update.sh 2>/dev/null || return 0
  sh /data/harmony/update.sh icons-back >> "$LOG" 2>&1 < /dev/null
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

# watching: 0 while the watch command runs. _pid: its pid
watching() {
  _pid=$(cat "$WATCH_PID" 2>/dev/null)
  [ -n "$_pid" ] && grep -q update_trial "/proc/$_pid/cmdline" 2>/dev/null
}

# updating: 0 while an update runs
updating() {
  _pid=$(cat /tmp/ota_update.lock/pid 2>/dev/null)
  [ -n "$_pid" ] && [ -d "/proc/$_pid" ]
}

# --- before the switch ---

# keep: 0 also when no program changes, with nothing kept then. With a trial already there (refuses
# let this update in), what is kept stays the version known to work: only the new files differ.
keep() {
  active || { mkdir -p "$PREV/files" && chmod 700 "$PREV"; } || return 1
  touch "$PREV/start.1" "$PREV/start.2" "$PREV/start.3" || return 1
  rm -f "$PREV/list.new"
  while read -r _md5 _file; do
    if [ -f "$PREV/files$_file" ]; then
      _was=$(file_md5 "$PREV/files$_file")
    else
      # not a link: the Linux 6.18 root file system sets its links again at each start
      [ -f "$_file.new" ] && [ -f "$_file" ] && [ ! -L "$_file" ] || continue
      _was=$(file_md5 "$_file")
      [ "$_was" = "$_md5" ] && continue
      mkdir -p "$PREV/files${_file%/*}" && ln "$_file" "$PREV/files$_file" || return 1
    fi
    echo "$_was $_md5 $_file" >> "$PREV/list.new" || return 1
  done < "$2"
  if [ -f "$PREV/list" ]; then
    while read -r _was _md5 _file; do
      [ "$_was" = end ] || grep -q " $_file\$" "$2" || echo "$_was $_md5 $_file" >> "$PREV/list.new" || return 1
    done < "$PREV/list"
    # (active takes them back when this update is cut before its switch)
    echo end >> "$PREV/list.new" && cp "$PREV/version" "$PREV/version.before" &&
      cp "$PREV/list" "$PREV/list.before" || return 1
    flush
    mv -f "$PREV/list.new" "$PREV/list" && echo "$1" > "$PREV/version" && rm -f "$PREV/back"
    return
  fi
  [ -s "$PREV/list.new" ] || { drop; return 0; }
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

# installed: which programs are in place, "new", "old" (the switch never began), "mixed" (it is half
# done) or "other" (another install came since)
installed() {
  _new=1
  _old=1
  _mixed=1
  while read -r _was _md5 _file; do
    [ "$_was" = end ] && break
    _is=$(file_md5 "$_file")
    [ "$_is" = "$_md5" ] || _new=0
    [ "$_is" = "$_was" ] || _old=0
    [ "$_is" = "$_md5" ] || [ "$_is" = "$_was" ] || _mixed=0
  done < "$PREV/list"
  if [ $_new = 1 ]; then echo new; elif [ $_old = 1 ]; then echo old; elif [ $_mixed = 1 ]; then echo mixed; else echo other; fi
}

# active: 0 while an update is on trial or being undone (its programs are back already when only
# the end of that is missing). What is kept for anything else goes: the switch never began, or
# another install came since
active() {
  if whole "$PREV/list"; then
    _state=$(installed)
    # going back has not ended
    [ "$_state" = mixed ] && [ -f "$PREV/back" ] && return 0
    # an update during the trial never began its switch: the version before it is still on trial
    if { [ "$_state" = other ] || [ "$_state" = mixed ]; } && whole "$PREV/list.before"; then
      cp "$PREV/version.before" "$PREV/version" && mv -f "$PREV/list.before" "$PREV/list"
      _state=$(installed)
    fi
    case "$_state" in
      new) return 0 ;;
      old) [ -f "$PREV/back" ] && return 0 ;;
    esac
  fi
  drop
  return 1
}

# refuses [VERSION]: another version waits for the end of the trial. The one on trial may go on when its
# kernel was not written or its update was killed, and any version when only an update helps: a Hub
# whose kernel is incomplete must not restart (safe_reboot.sh).
refuses() {
  # first: active would take files that are half renamed for another install
  if [ -f "$PREV/back" ] && watching; then
    echo "The Hub is going back from v$(cat "$PREV/version"), which does not work. Nothing was changed: run the update again in a few minutes."
    return
  fi
  [ -n "$1" ] && active || return 1
  _on=$(cat "$PREV/version")
  if [ ! -f "$PREV/back" ] && [ "$_on" = "$1" ] &&
     { ! watching || [ -e /data/harmony/kernel_retry ] || [ -e /tmp/harmony_kernel_incomplete ]; }; then
    return 1
  elif watching; then
    echo "The Hub still checks that v$_on works, which takes up to 10 minutes after its start. Nothing was changed: run the update again then."
  elif [ -e /tmp/harmony_kernel_incomplete ]; then
    return 1
  else
    echo "The update to v$_on is not finished. Nothing was changed: restart the Hub to finish it, then run the update again."
  fi
}

# The files of settings. Not the package's files (its scripts are executable), what an update or a
# start writes itself, nor what is state: the running activity, the number by which the remotes know
# their configuration, and what is installed on them. The network stays too, as Wi-Fi does: the Hub
# keeps the address at which it is found.
settings_files() {
  for _file in /data/harmony/* /data/harmony/config/*; do
    [ -f "$_file" ] && [ ! -L "$_file" ] && [ ! -x "$_file" ] || continue
    case "${_file##*/}" in
      cacert.pem|platform|VERSION|latest_version|remote_ui.version|installed_build|kernel_retry) continue ;;
      reboot_counter|install_switch|ota_plugins_moved|update_*|*.gz) continue ;;
      current_activity|config_version|remote_plugins.json|ethernet.conf*) continue ;;
      *.new|*.tmp|*.tmp.*|*.corrupt-*) continue ;;
    esac
    echo "$_file"
  done
}

# keep_setting FILE: the services still run and may write it meanwhile (three tries) or remove it
keep_setting() {
  mkdir -p "$PREV/files${1%/*}" || return 1
  for _try in 1 2 3; do
    if cp -p "$1" "$PREV/files$1" 2>/dev/null; then
      _md5=$(file_md5 "$PREV/files$1")
      [ -n "$_md5" ] && [ "$(file_md5 "$1")" = "$_md5" ] && { echo "$_md5 $1" >> "$PREV/settings.new"; return; }
    fi
    [ -e "$1" ] || { rm -f "$PREV/files$1"; return 0; }
  done
  return 1
}

save_settings() {
  [ -f "$PREV/settings" ] && return 0
  rm -f "$PREV/settings.new"
  settings_files | while read -r _file; do
    keep_setting "$_file" || exit 1
  done || return 1
  echo end >> "$PREV/settings.new" && whole "$PREV/settings.new" || return 1
  # (random: JFFS2 compresses)
  dd if=/dev/urandom of="$PREV/room" bs=1024 count=64 2>/dev/null || rm -f "$PREV/room"
  flush
  mv -f "$PREV/settings.new" "$PREV/settings"
}

# begin [boot]
begin() {
  # a switch that was cut comes first; one that cannot be finished now is undone, or waits for the
  # next start
  if [ -f "$SWITCH_LIST" ]; then
    [ -f "$PREV/back" ] && [ "$(previous_files | md5sum)" = "$(md5sum < "$SWITCH_LIST")" ] && remove_added
    sh /data/harmony/finish_install.sh >> "$LOG" 2>&1
    if [ -f "$SWITCH_LIST" ]; then
      [ "$1" = boot ] && undo_switch
      return 0
    fi
  fi
  # the rest of a cut switch was damaged and is dropped: some new files are in place already
  if [ "$1" = boot ] && can_undo && [ "$(installed)" = mixed ]; then
    going_back_files && go_back
    return 0
  fi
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
    _start=""
    for _file in "$PREV"/start.*; do
      [ -f "$_file" ] && _start=$_file
    done
    if [ -z "$_start" ]; then
      go_back starts
      return
    fi
    rm -f "$_start"
    flush
  fi
  watching && kill -9 "$_pid"
  sh /data/harmony/update_trial.sh watch > /dev/null 2>&1 < /dev/null &
  echo $! > "$WATCH_PID"
}

# can_undo: 0 when an update that is not whole in place can go back. No service of it has run, so the
# settings are still the ones of the previous version. Not when that is not certain (going back had
# begun), nor for an update during the trial of another: some files are of neither version of its list.
can_undo() {
  whole "$PREV/list" && [ ! -f "$PREV/list.before" ] && [ ! -f "$PREV/back" ]
}

going_back_files() {
  echo files > "$PREV/back.new" && mv -f "$PREV/back.new" "$PREV/back"
}

# kept_whole: 0 when every kept program is
kept_whole() {
  while read -r _was _md5 _file; do
    [ "$_was" = end ] && break
    [ "$(file_md5 "$PREV/files$_file")" = "$_was" ] || return 1
  done < "$PREV/list"
}

# undo_switch: goes back from an update that cannot put every new file in place. Not when a kept file
# is damaged: a later start may still finish the switch.
undo_switch() {
  [ -n "$(waiting)" ] && can_undo && kept_whole || return
  # one rename both ends the switch and begins going back: a cut leaves one of them
  mv -f "$SWITCH_LIST" "$PREV/back" || return
  sh /data/harmony/finish_install.sh   # without a list: the new names go
  go_back
}

watch() {
  trap '' HUP
  _begin=$(uptime_secs)
  _good=$_begin
  _seen=""
  while [ -f "$PREV/list" ]; do
    sleep "$POLL"
    # an update that may run during a trial (refuses): judged from its end on, as it stops the services
    updating && { _begin=$(uptime_secs); _good=$_begin; _seen=""; continue; }
    _now=$(uptime_secs)
    if all_up && [ "$_pids" = "$_seen" ]; then
      [ $((_now - _good)) -ge "$GOOD" ] && ! updating || continue
      say "v$(cat "$PREV/version") works"
      drop
      icons_back
    else
      _good=$_now
      _seen=$_pids
      [ $((_now - _begin)) -ge "$LIMIT" ] || continue
      active || return 0
      # (every service is up, but not the same process as before: one that keeps ending)
      _down=${_down:-restarts}
      echo "$_down" > "$PREV/back"
      # one that began meanwhile: it holds its lock before it looks for "back", so one of the two stops
      updating && { rm -f "$PREV/back"; continue; }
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

# remove_added: the settings that came during the trial go (a mark that they were migrated would
# stay beside the ones from before). Once the switch is certain, and before it: later, the version
# that is back may have written new ones.
remove_added() {
  whole "$PREV/settings" || return   # else every setting would be one that was added
  settings_files | while read -r _file; do
    sed 's/^[^ ]* //' "$PREV/settings" | grep -qxF -- "$_file" || rm -f "$_file"
  done
}

# put_back: every previous file beside its place under a second name (no room needed), then the switch
# of an update. 1: what was kept is damaged, 2: not finished.
put_back() {
  whole "$PREV/settings" || return 1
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
  remove_added
  sh /data/harmony/finish_install.sh
}

# waiting: the lines of the list of a switch whose files still wait
waiting() {
  while read -r _md5 _file; do
    [ -f "$_file.new" ] && echo "$_md5 $_file"
  done < "$SWITCH_LIST"
}

# list_waiting: the list of a switch with only the files that still wait. The services may write the
# settings that are in place until the next start, which would take those for damaged.
list_waiting() {
  waiting > "$SWITCH_LIST.new"
  echo end >> "$SWITCH_LIST.new" && whole "$SWITCH_LIST.new" || return
  flush
  mv -f "$SWITCH_LIST.new" "$SWITCH_LIST"
}

# go_back [REASON]: with the services stopped
go_back() {
  _bad=$(cat "$PREV/version")
  _to=$(cat "$PREV/prev_version")
  whole "$PREV/back" && going_back_files   # undo_switch
  # not kept yet, as no service of the update ran (after the new files went: on a full flash they
  # took the room). Without them put_back does nothing
  [ "$(cat "$PREV/back" 2>/dev/null)" = files ] && save_settings
  rm -f "$PREV/room"   # first: on a full flash "back" needs it already
  [ -s "$PREV/back" ] || echo "$1" > "$PREV/back"
  say "v$_bad does not work ($(cat "$PREV/back")): going back to v$_to"
  # (old: a switch that a start finished. The settings may have changed since, and stay)
  [ "$(installed)" = old ] || put_back >> "$LOG" 2>&1
  _rc=$?
  # a file that could not be renamed: once more, before the services start
  [ $_rc = 2 ] && [ -f "$SWITCH_LIST" ] && { sh /data/harmony/finish_install.sh >> "$LOG" 2>&1; _rc=$?; }
  if [ $_rc != 0 ] && [ -f "$SWITCH_LIST" ]; then
    list_waiting
    say "not every previous file could be put in place: again at the next start"
    return
  fi
  if [ $_rc != 0 ] && [ "$(installed)" = mixed ]; then
    say "the previous files could not be put back beside the new ones: again at the next start"
    return
  fi
  if [ $_rc != 0 ]; then
    # not tried again later: the settings of today would replace the ones changed until then
    say "what was kept is damaged, or there is no room to put it back: v$_bad stays"
    rm -f "$SWITCH_LIST.new"
    sh /data/harmony/finish_install.sh   # without a list: the new names go
    drop
    return
  fi
  for _file in /data/harmony/VERSION /data/harmony/remote_ui.version /etc/harmony_version; do
    echo "$_to" > "$_file.new" && mv -f "$_file.new" "$_file"
  done
  if [ -f "$PREV/prev_installed_build" ]; then
    cp "$PREV/prev_installed_build" /data/harmony/installed_build.new &&
      mv -f /data/harmony/installed_build.new /data/harmony/installed_build
  else
    rm -f /data/harmony/installed_build
  fi
  # the remotes take any other number than theirs for a new configuration: one that none has yet
  _n=$(cat /data/harmony/config_version 2>/dev/null)
  case "$_n" in
    ''|*[!0-9]*) ;;
    *) echo $((_n % 255 + 1)) > /data/harmony/config_version.new &&
         mv -f /data/harmony/config_version.new /data/harmony/config_version ;;
  esac
  # a remote image of the version that did not work, which hub_rf kept for a resume (update.sh too)
  rm -f /tmp/remote_ui.ota.gz /tmp/remote_manifest.json /tmp/remote_manifest.json.sig \
        /tmp/remote_ui.ota.channel /tmp/remote_ui-shared.ota.gz /tmp/remote_ui-shared.ota.channel
  printf 'version=%s\nto=%s\nreason=%s\n' "$_bad" "$_to" "$(cat "$PREV/back")" > "$ROLLED_BACK.new" &&
    mv -f "$ROLLED_BACK.new" "$ROLLED_BACK"
  drop
  icons_back
  flush
  say "v$_to is back"
}

case "$1" in
  keep) keep "$2" "$3" || { drop; exit 1; } ;;
  refuses) refuses "$2" ;;
  start) begin ;;
  boot) begin boot ;;
  watch) watch ;;
  *) echo "usage: $0 keep VERSION PENDING | refuses [VERSION] | start | boot | watch" >&2; exit 2 ;;
esac

#!/bin/sh
# update.sh - Hub OTA software check and apply script

BB=""
if [ -x /cache/bin/busybox ]; then
  BB="/cache/bin/busybox"
elif [ -x /data/harmony/bin/busybox ]; then
  BB="/data/harmony/bin/busybox"
else
  BB="busybox"
fi

# Downloads use hub_fetch, which checks the server certificate against the CA bundle (it loads
# /data/harmony/lib/libbearssl.so.0; the stock ld-uClibc ignores rpath, hence LD_LIBRARY_PATH).
# busybox wget (checks no certificate) is used only when hub_fetch or its library is missing (a
# Hub still on an older release) or the CA bundle is missing. Either way nothing downloaded here is trusted
# until hub_util ota-verify has checked it: the Ed25519 signature of manifest.json against the
# release keys built into the firmware, then the SHA-256 of every file against the signed manifest.
# So when the certificate check fails (a clock not set yet, a server on a root outside the bundle),
# a file the signature covers is fetched again without it (and without the token of a private
# source) and the signature decides, as before hub_fetch existed: otherwise the update that would
# bring a new CA bundle could never be fetched. The version check (VERSION files, the GitHub
# release list) is never fetched that way: nothing signs it.
WGET="$BB wget"
# HARMONY_HUB_UTIL: the rescue boot (build/kernel6/rc.sh) runs this script from the root image with
# the image's hub_util; the flash's is as old as the day the data moved to the stick
HUB_UTIL="${HARMONY_HUB_UTIL:-/data/harmony/bin/hub_util}"
HUB_FETCH=/data/harmony/bin/hub_fetch
HUB_LIB=/data/harmony/lib
CA_BUNDLE=/data/harmony/cacert.pem
USE_FETCH=""
# Largest download kept in /tmp (RAM): a wrong server cannot fill it
FETCH_MAX=16777216
TAR="$BB tar"

CMD="${1:-apply}"
SLOT_ARG="1"
if [ "$CMD" = "remote" ] || [ "$CMD" = "elite" ]; then
  if [ -n "${2:-}" ] && [ "$2" = "1" -o "$2" = "2" ]; then
    SLOT_ARG="$2"
    REPO_ARG="${3:-}"
    TOKEN_ARG="${4:-}"
  else
    REPO_ARG="${2:-}"
    TOKEN_ARG="${3:-}"
  fi
elif [ "$CMD" = "kpkg-install" ] || [ "$CMD" = "kpkg-remove" ]; then
  KPKG_ARG="${2:-}"
  REPO_ARG="${3:-}"
  TOKEN_ARG="${4:-}"
else
  REPO_ARG="${2:-}"
  TOKEN_ARG="${3:-}"
fi

OTA_STABLE="https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4"
OTA_BETA="https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-beta"
# The 64-bit time line ("v4-time64": uClibc-ng 1.0.59, payload/source/ota_source.h) has branches
# of its own: a Hub whose hub_util refuses its manifests (4.0.0 and older) never sees it. Each v4
# branch names the newest release of its time64 branch in VERSION_TIME64 (follow_time64).
OTA_V4_STABLE="$OTA_STABLE"
OTA_V4_BETA="$OTA_BETA"
OTA_T64_STABLE="https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64"
OTA_T64_BETA="https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-beta-time64"
# The platform of the running root file system (build/build_rootfs6.sh; in the squashfs, so no
# file in the overlay can hide it). None: a root file system from before the marker, v4.
ROM_PLATFORM=$(tr -d '\r\n ' 2>/dev/null < /rom/etc/harmony/platform)
[ -n "$ROM_PLATFORM" ] || ROM_PLATFORM=v4
if [ "$ROM_PLATFORM" = v4-time64 ]; then
  OTA_STABLE="$OTA_T64_STABLE"
  OTA_BETA="$OTA_T64_BETA"
fi
DEFAULT_OTA="$OTA_STABLE"
# Update channel (POST /api/update-channel): "beta" follows the pre-releases and drafts (branch
# ota-beta, scripts/publish_ota.py --channel beta) as well as the full releases
# (pick_official_branch); anything else the stable releases
UPDATE_CHANNEL=stable
# The channel is parsed in one place, "hub_util ota-channel" (payload/source/ota_channel.h): stable,
# beta, or a development channel (nightly, pr:<N>, branch:<name>; docs/DEV_BUILDS.md) that this
# firmware can follow. A hub_util without that command (an older one) reads only "beta": every other
# value is the stable channel there, never a development one.
CHANNEL_KIND=stable
DEV_CHANNEL=0
DEV_URL=""
DEV_SWITCH=0
if [ -x "$HUB_UTIL" ] && _och=$("$HUB_UTIL" ota-channel 2>/dev/null) && echo "$_och" | grep -q '^channel='; then
  CHANNEL_KIND=$(echo "$_och" | sed -n 's/^kind=//p')
  if [ "$(echo "$_och" | sed -n 's/^dev=//p')" = 1 ]; then
    DEV_URL=$(echo "$_och" | sed -n 's/^url=//p')
    case "$DEV_URL" in
      https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-dev/*|https://raw.githubusercontent.com/iranl/harmony-ng/ota-dev/*)
        DEV_URL="https://raw.githubusercontent.com/Harmony-NG/harmony-ng/${DEV_URL#https://raw.githubusercontent.com/*/harmony-ng/}"
        DEV_CHANNEL=1
        UPDATE_CHANNEL=$(echo "$_och" | sed -n 's/^channel=//p')
        [ "$(echo "$_och" | sed -n 's/^switch=//p')" = 1 ] && DEV_SWITCH=1 ;;
      *) DEV_URL=""; CHANNEL_KIND=stable ;;
    esac
  else
    case "$CHANNEL_KIND" in beta) ;; *) CHANNEL_KIND=stable ;; esac
  fi
  [ "$CHANNEL_KIND" = beta ] && UPDATE_CHANNEL=beta
else
  [ -f /data/harmony/update_channel ] && [ "$(tr -d ' \r\n' < /data/harmony/update_channel 2>/dev/null)" = beta ] && UPDATE_CHANNEL=beta
  CHANNEL_KIND="$UPDATE_CHANNEL"
fi
[ "$UPDATE_CHANNEL" = beta ] && DEFAULT_OTA="$OTA_BETA"
# The development builds' branch (one folder per build)
OTA_DEV="https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-dev"
# A usable update source: http(s):// and URL characters only (it ends up in wget arguments).
repo_ok() {
  case "$1" in
    http://*|https://*) ;;
    *) return 1 ;;
  esac
  case "$1" in
    *[!A-Za-z0-9._/:@~-]*) return 1 ;;
  esac
  return 0
}
# Source order: the argument, the update_repo setting, (remote commands) the source of the last
# check so the remote gets the release the Hub checked, then the default.
if [ -z "$REPO_ARG" ] && [ -f /data/harmony/config/settings.json ]; then
  SET_REPO=$(sed -n 's/.*"update_repo"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' /data/harmony/config/settings.json 2>/dev/null | sed -n 1p)
  repo_ok "$SET_REPO" && REPO_ARG="$SET_REPO"
fi
if [ "$CMD" = "remote" -o "$CMD" = "elite" -o "$CMD" = "fetch-remote" -o "$CMD" = "fetch-remote-ota" -o "$CMD" = "repair-tls" ] && [ -z "$REPO_ARG" ] && [ -f /data/harmony/update_state.conf ]; then
  CONF_REPO=$(grep '^source=' /data/harmony/update_state.conf 2>/dev/null | cut -d= -f2- | tr -d '\r\n ')
  [ -n "$CONF_REPO" ] && REPO_ARG="$CONF_REPO"
fi
REPO="${REPO_ARG:-$DEFAULT_OTA}"
REPO="${REPO%/}"
REPO="${REPO%/bin/mips}"
REPO="${REPO%/}"
[ -z "$REPO" ] && REPO="$DEFAULT_OTA"
# former iranl/harmony-ng URLs (saved before the org move) become Harmony-NG/harmony-ng
case "$REPO" in
  https://raw.githubusercontent.com/iranl/harmony-ng/*)
    REPO="https://raw.githubusercontent.com/Harmony-NG/harmony-ng/${REPO#https://raw.githubusercontent.com/iranl/harmony-ng/}" ;;
esac
# the v3 releases' official source (a setting kept from before the migration): v4 is on ota4
[ "$REPO" = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota" ] && REPO="$OTA_STABLE"
# The other platform's official branches mean this platform's: the web UI passes the v4 stable
# URL (frontend update_source.js), the programs of a v4 Hub too (HARMONY_OTA_DEFAULT_URL), and
# update_state.conf may hold a time64 branch that a check followed (follow_time64) while the
# remote commands want this Hub's own release
case "$REPO" in
  "$OTA_V4_STABLE"|"$OTA_T64_STABLE") REPO="$OTA_STABLE" ;;
  "$OTA_V4_BETA"|"$OTA_T64_BETA") REPO="$OTA_BETA" ;;
esac
# the web UI passes the stable URL by default: on the beta channel that means the beta branch
[ "$UPDATE_CHANNEL" = beta ] && [ "$REPO" = "$OTA_STABLE" ] && REPO="$OTA_BETA"
# A development channel: always the build's folder on the official branch, whatever the argument,
# the update_repo setting or the last check named (the development key signs only those builds),
# and no token (it is public). Stable and beta: a source in the development branch is left from a
# development channel (update_state.conf of an earlier check) and is not used.
if [ "$DEV_CHANNEL" = 1 ]; then
  REPO="$DEV_URL"
  TOKEN_ARG=""
else
  case "$REPO" in
    "$OTA_DEV"|"$OTA_DEV"/*) REPO="$DEFAULT_OTA" ;;
  esac
fi


TIMESTAMP=$(date +%s 2>/dev/null || echo 1)

# State of the last apply for GET /api/update-status: running, restarting (with the new version)
# or failed, run= the id of the apply (update_run: one per apply, the same in running, restarting
# and failed, so two applies that fail the same way are two changes for hub_daemon's clients), and
# since= the seconds since boot (hub_daemon ends a "running" older than 30 minutes on that clock,
# which SNTP never steps). In RAM: a reboot clears it; the new hub_daemon ends "restarting" when
# it starts. Written to a temporary file and renamed: hub_daemon's watcher polls it and must never
# read a half-written file (an empty one reads as idle).
UPDATE_STATE=/tmp/hub_update.state
UPDATE_RUN=
set_update_state() {
  _since=$(now_secs)
  { echo "state=$1"; [ -z "$2" ] || echo "version=$2"; [ -z "$UPDATE_RUN" ] || echo "run=$UPDATE_RUN"
    [ -z "$_since" ] || echo "since=$_since"; } > "$UPDATE_STATE.tmp" 2>/dev/null &&
    mv -f "$UPDATE_STATE.tmp" "$UPDATE_STATE" 2>/dev/null || true
}
# An apply id as hub_daemon reads it: 1 to 40 letters, digits and '-'
valid_update_run() {
  case "$1" in ''|*[!0-9A-Za-z-]*) return 1 ;; esac
  [ ${#1} -le 40 ]
}
# A new apply id (an apply started on the Hub, not by hub_daemon): the kernel's random UUID, else
# the uptime, this shell's pid and its start time, which no other process of this boot shares
new_update_run() {
  _r=""
  read -r _r 2>/dev/null < /proc/sys/kernel/random/uuid
  if valid_update_run "$_r"; then echo "$_r"; return; fi
  echo "$(now_secs)-$$-$(proc_start $$)"
}

# fetch_once URL DST TIMEOUT OPTION...: one hub_fetch run; its messages go to stderr and to
# $FETCH_ERR. The token goes in a header file (mode 600), not on the command line (ps shows it).
# FETCH_NO_TOKEN=1: sent without the token (a server whose certificate was not checked).
# FETCH_TOKEN: the token for this download (download_retry sets it; empty off the source).
FETCH_ERR=/tmp/.update_fetch.$$.err
FETCH_HDR=/tmp/.update_fetch.$$.hdr
FETCH_NO_TOKEN=
FETCH_TOKEN=
fetch_once() {
  _u="$1"; _d="$2"; _t="$3"; shift 3
  if [ -n "$FETCH_TOKEN" ] && [ -z "$FETCH_NO_TOKEN" ]; then
    (umask 077; echo "Authorization: token ${FETCH_TOKEN}" > "$FETCH_HDR")
    LD_LIBRARY_PATH="$HUB_LIB" "$HUB_FETCH" -T "$_t" --max "$FETCH_MAX" --header-file "$FETCH_HDR" "$@" -o "$_d" "$_u" 2>"$FETCH_ERR"
  else
    LD_LIBRARY_PATH="$HUB_LIB" "$HUB_FETCH" -T "$_t" --max "$FETCH_MAX" "$@" -o "$_d" "$_u" 2>"$FETCH_ERR"
  fi
  _rc=$?
  rm -f "$FETCH_HDR" 2>/dev/null
  cat "$FETCH_ERR" >&2 2>/dev/null
  return $_rc
}

# download_retry URL DST [TIMEOUT] [ATTEMPTS] [signed]: "signed" marks a file the release signature
# covers (the manifest, its signature, and files checked against the signed manifest before use).
# Only such a file is fetched again without the certificate check when TLS fails, and never with
# the token. Anything else (VERSION files, the GitHub release list) is not: an unchecked server
# could show any version and would get the token of a private source.
download_retry() {
  local url="$1"
  local dst="$2"
  local timeout="${3:-12}"
  local max_attempts="${4:-3}"
  local signed="$5"
  local i=1
  # The token is for the configured source only. The one URL elsewhere is the GitHub release
  # list (do_check's fallback): asked only for the GitHub repository the source is on (the
  # default source: the public project), never for another source, and never with the token (a
  # private source's token went to GitHub).
  FETCH_TOKEN="$TOKEN_ARG"
  case "$url" in
    "$REPO"/*) ;;
    https://api.github.com/*)
      case "$REPO" in
        https://raw.githubusercontent.com/*/*) ;;
        *) return 1 ;;
      esac
      _gh_repo=$(echo "${REPO#https://raw.githubusercontent.com/}" | cut -d/ -f1-2)
      case "$url" in
        "https://api.github.com/repos/$_gh_repo/"*) ;;
        *) return 1 ;;
      esac
      FETCH_TOKEN="" ;;
    *) FETCH_TOKEN="" ;;
  esac
  # never in clear: a source without TLS gets no token
  case "$REPO" in
    https://*) ;;
    *) FETCH_TOKEN="" ;;
  esac
  fetch_usable
  while [ $i -le $max_attempts ]; do
    [ -n "$LED_UPDATING" ] && led_keep
    rm -f "$dst" 2>/dev/null
    # the header is one argument: unquoted, the token was passed to wget as extra URLs
    if [ "$USE_FETCH" = 1 ]; then
      fetch_once "$url" "$dst" "$timeout" --ca "$CA_BUNDLE"
      # any TLS failure (a certificate, an unsupported signature, "TLS error N"): for a signed
      # update file the release signature decides, not TLS
      if [ ! -s "$dst" ] && grep -q 'TLS' "$FETCH_ERR" 2>/dev/null; then
        _why=$(sed -n 's/^hub_fetch: [^ ]*: //p' "$FETCH_ERR" | sed -n 1p)
        if [ "$signed" = signed ]; then
          echo "[!] ${url%%\?*}: ${_why}. Fetched again without the certificate check and without the token: the release signature decides." >&2
          FETCH_NO_TOKEN=1
          fetch_once "$url" "$dst" "$timeout" --insecure
          FETCH_NO_TOKEN=
        else
          echo "[!] ${url%%\?*}: ${_why}. Not fetched without the certificate check: no signature covers this file." >&2
        fi
      fi
    elif [ -n "$FETCH_TOKEN" ]; then
      $WGET -q -T "$timeout" --header "Authorization: token ${FETCH_TOKEN}" -O "$dst" "$url" 2>/dev/null
    else
      $WGET -q -T "$timeout" -O "$dst" "$url" 2>/dev/null
    fi
    if [ -s "$dst" ]; then
      rm -f "$FETCH_ERR" 2>/dev/null
      return 0
    fi
    i=$((i + 1))
    # a wait between attempts only: after the last one it only delays the caller
    if [ $i -le $max_attempts ]; then
      sleep 1
    fi
  done
  rm -f "$FETCH_ERR" 2>/dev/null
  return 1
}

# Download manifest.json and manifest.json.sig into $1 and verify the signature for the Hub's
# channel; prints the version, with $2 = class "<version> <release|dev>" (the key that signed it).
# Fails when either is missing or the signature does not match a key the channel accepts.
# $3: the tries per file (3).
fetch_signed_manifest() {
  local dir="$1"
  local want_class="$2"
  local tries="${3:-3}"
  rm -f "$dir/manifest.json" "$dir/manifest.json.sig"
  if ! download_retry "${REPO}/manifest.json?_=${TIMESTAMP}" "$dir/manifest.json" 10 "$tries" signed; then
    echo "[-] Release manifest (manifest.json) missing from ${REPO}." >&2
    return 1
  fi
  if ! download_retry "${REPO}/manifest.json.sig?_=${TIMESTAMP}" "$dir/manifest.json.sig" 10 "$tries" signed; then
    echo "[-] Release signature (manifest.json.sig) missing from ${REPO}." >&2
    return 1
  fi
  if [ ! -x "$HUB_UTIL" ]; then
    echo "[-] $HUB_UTIL missing: cannot check the release signature." >&2
    return 1
  fi
  if [ "$want_class" = class ]; then
    # a hub_util that does not know --class (older) checks release keys only
    _vc=$("$HUB_UTIL" ota-verify --class "$dir/manifest.json" "$dir/manifest.json.sig" 2>/dev/null)
    case "$_vc" in
      *" release"|*" dev") echo "$_vc"; return 0 ;;
    esac
    _vc=$("$HUB_UTIL" ota-verify "$dir/manifest.json" "$dir/manifest.json.sig") || return 1
    [ -n "$_vc" ] || return 1
    echo "$_vc release"
    return 0
  fi
  "$HUB_UTIL" ota-verify "$dir/manifest.json" "$dir/manifest.json.sig"
}

# Whether hub_fetch checks certificates here (it and its library and the CA bundle are there).
# A development channel needs it: the build list and the VERSION file are not signed, and
# without it every download is busybox wget, which checks no certificate.
fetch_usable() {
  if [ -z "$USE_FETCH" ]; then
    USE_FETCH=0
    if [ -x "$HUB_FETCH" ] && [ -s "$CA_BUNDLE" ] && LD_LIBRARY_PATH="$HUB_LIB" "$HUB_FETCH" --probe >/dev/null 2>&1; then
      USE_FETCH=1
    fi
  fi
  [ "$USE_FETCH" = 1 ]
}

# Check downloaded files (key=path ...) against the signed manifest in $TMPDIR.
verify_files() {
  "$HUB_UTIL" ota-verify "$TMPDIR/manifest.json" "$TMPDIR/manifest.json.sig" "$@" >/dev/null
}

# The programs, scripts and libraries of an update are written beside the installed ones first
# (pend_file: <file>.new, checked by MD5). Only when all of them are there, and the web UI too, are
# they renamed over the installed files, all together (switch_files). So an update that fails (flash
# full) or is cut (power) leaves the old programs, never some new and some old (issue #917). This
# takes little more flash than one file at a time: a running program keeps its old file's blocks
# until it exits anyway. VERSION is written only after every file is in place.
# The icon archive, the web UI of the modular fallback and the TLS repair replace one file at a
# time (install_file): each file is whole, the old or the new one.
# PENDING: the files of this run, "<md5> <file>", in RAM.
# SWITCH_LIST: the same list on flash, there only while the renames run (finish_install.sh).
INSTALLING=""
PENDING=/tmp/ota_pending
SWITCH_LIST=/data/harmony/install_switch
# The trial of an installed update, and what it keeps of the version before (there during a trial)
TRIAL=/data/harmony/update_trial.sh
TRIAL_PREV=/data/harmony/update_prev

file_md5() {
  md5sum "$1" 2>/dev/null | cut -d' ' -f1
}

# write_new SRC DEST MODE MD5: DEST.new is a whole copy of SRC (whose MD5 is given). 2, with nothing
# written, when DEST already matches; 1 when it could not be written.
write_new() {
  if [ -z "$4" ]; then
    echo "[-] Cannot read $1."
    return 1
  fi
  if [ -f "$2" ] && [ ! -L "$2" ] && [ "$(file_md5 "$2")" = "$4" ]; then
    chmod "$3" "$2" 2>/dev/null
    return 2
  fi
  rm -f "$2.new" 2>/dev/null
  if ! cp "$1" "$2.new" 2>/dev/null || [ "$(file_md5 "$2.new")" != "$4" ] || \
     ! chmod "$3" "$2.new" 2>/dev/null; then
    echo "[-] Could not write $2.new (flash full?)."
    rm -f "$2.new" 2>/dev/null
    return 1
  fi
  return 0
}

# install_file SRC DEST MODE: replace DEST with SRC; skipped when DEST already matches.
install_file() {
  INSTALLING="$2.new"
  write_new "$1" "$2" "$3" "$(file_md5 "$1")"
  _if_rc=$?
  if [ $_if_rc = 0 ] && ! mv -f "$2.new" "$2" 2>/dev/null; then
    echo "[-] Could not rename $2.new to $2."
    rm -f "$2.new" 2>/dev/null
    _if_rc=1
  fi
  INSTALLING=""
  [ $_if_rc != 1 ]
}

# pend_file SRC DEST MODE: DEST.new holds SRC for switch_files; nothing when DEST already matches.
# Listed before it is written, so that pending_drop finds the part of a copy that was killed.
pend_file() {
  _pf_md5=$(file_md5 "$1")
  echo "$_pf_md5 $2" >> "$PENDING" || return 1
  write_new "$1" "$2" "$3" "$_pf_md5"
  [ $? != 1 ]
}

# pending_drop: the new files of an update that stopped before switch_files go. Not once the list is
# on flash: some may be in place already, and finish_install.sh puts the rest there.
pending_drop() {
  [ -e "$SWITCH_LIST" ] && return 0
  [ -f "$PENDING" ] || return 0
  while read -r _pd_md5 _pd_file; do
    [ -n "$_pd_file" ] && rm -f "$_pd_file.new" 2>/dev/null
  done < "$PENDING"
  rm -f "$PENDING" "$SWITCH_LIST.new" 2>/dev/null
}

# scripts_parse: 1 when a new script has a syntax error: the Hub could not start with it, nor go
# back by itself
scripts_parse() {
  while read -r _sp_md5 _sp_file; do
    [ -f "$_sp_file.new" ] || continue
    case "$(sed -n 1p "$_sp_file.new" 2>/dev/null | tr -d '\000')" in '#!/bin/sh'*) ;; *) continue ;; esac
    sh -n "$_sp_file.new" 2>/dev/null && continue
    echo "[-] $_sp_file of this version is damaged. The installed programs were not changed."
    return 1
  done < "$PENDING"
}

# keep_previous: the programs in place stay on flash until the new ones have proved to work
# (update_trial.sh). Never a reason to stop the update. Not for a crossing: they would not run on
# the new root file system. Not when plugins wait in RAM: they need the room the old programs free.
keep_previous() {
  [ -z "$STAGE" ] && [ -f "$TRIAL" ] || return 0
  [ ! -f "$PLUGIN_MARK" ] && sh "$TRIAL" keep "$NEW_VER" "$PENDING" 2>/dev/null && return 0
  rm -rf "$TRIAL_PREV" 2>/dev/null
  echo "[!] The previous version could not be kept (not enough room?): the Hub cannot go back to it by itself if v${NEW_VER} does not work."
}

# restart_services: the installed programs start; update_trial.sh watches them when they are new
restart_services() {
  [ -x /data/harmony/init.sh ] || return 0
  [ -f "$TRIAL" ] && sh "$TRIAL" start >/dev/null 2>&1 </dev/null
  /data/harmony/init.sh restart >/dev/null 2>&1 </dev/null &
}

# changed: the lines of PENDING whose file changes. So one that is in the list on flash and no longer
# has its <file>.new is in place (init.sh)
changed() {
  while read -r _ch_md5 _ch_file; do
    [ -f "$_ch_file.new" ] && echo "$_ch_md5 $_ch_file"
  done < "$PENDING"
}

# switch_files: every pending file takes its place. The list goes to flash whole (a rename) after
# the files, so a cut before it leaves the old files and a cut after it is finished by init.sh.
# init.sh is last in it: the installed one is the one that knows a switch may be unfinished.
switch_files() {
  _sw_finish=/data/harmony/finish_install.sh
  [ -f "$_sw_finish" ] || _sw_finish="$TMPDIR/pkg/scripts/finish_install.sh"
  if [ ! -f "$_sw_finish" ]; then
    echo "[-] /data/harmony/finish_install.sh is missing: install this version from a PC (build/deploy_hub.py). The installed programs were not changed."
    return 1
  fi
  scripts_parse || return 1
  { changed | grep -v '/init\.sh$'; changed | grep '/init\.sh$'; echo end; } > "$SWITCH_LIST.new" 2>/dev/null
  if [ "$(sed -n '$p' "$SWITCH_LIST.new" 2>/dev/null)" != end ]; then
    echo "[-] Could not write $SWITCH_LIST (flash full?). The installed programs were not changed: free space and run the update again."
    return 1
  fi
  keep_previous
  kernel_retry_early
  stage_supersede
  /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true
  if ! mv -f "$SWITCH_LIST.new" "$SWITCH_LIST" 2>/dev/null; then
    echo "[-] Could not write $SWITCH_LIST. The installed programs were not changed: run the update again."
    return 1
  fi
  sh "$_sw_finish"
  case $? in
    0) rm -f "$PENDING" 2>/dev/null; return 0 ;;
    2) echo "[-] Not every new file could be put in place: restart the Hub, which finishes it, then run the update again." ;;
    *) echo "[-] The installed programs were not changed: run the update again." ;;
  esac
  return 1
}

# link_kept SRC DEST PKG: 0 when DEST is a link that stays instead of getting a copy of SRC: a
# link to hub_util when SRC equals the package's hub_util (applets come as a copy of it, and
# link_hub_util makes them links again after the install), or a link to a file equal to SRC. Writing
# SRC over such a link only writes a copy of what it points to. A dangling link, a package without
# hub_util or a file that differs gets its copy, as before.
link_kept() {
  [ -L "$2" ] && [ -e "$2" ] || return 1
  _lk=$(file_md5 "$1")
  [ -n "$_lk" ] || return 1
  # -ef (the same file once links are followed): not POSIX, but in the test of BusyBox ash (also
  # the stock 1.13.4) and dash
  # shellcheck disable=SC3013
  if [ "$2" -ef /data/harmony/bin/hub_util ]; then
    [ "$_lk" = "$(file_md5 "$3/bin/hub_util")" ]
    return
  fi
  [ "$_lk" = "$(file_md5 "$2")" ]
}

# BUNDLE_BINS: Binaries of the unified package that go to /data/harmony/bin
BUNDLE_BINS="hub_daemon hub_fetch hub_rf hub_btstack dropbearmulti"

# STAGE: set for a crossing to another platform (platform_guard): the package's programs and
# libraries go to $STAGE/bin and $STAGE/lib instead of /data/harmony, beside the staged root file
# system, and that root file system's rc.sh (build/kernel6/rc.sh) puts them in place at its first
# boot, before anything runs them. Until then the old programs keep running on the old root file
# system, and a crossing that does not get there leaves them. Not staged: the SSH server and
# BusyBox (the new root file system brings its own; rc.sh links them).
STAGE=""
STAGE_DIR=/cache/kernel6/stage

# install_bundle PKG: write every file of the unpacked package beside the installed one (pend_file;
# the icon archive in place); stops at the first failure.
install_bundle() {
  _pkg="$1"
  # A. Scripts -> /data/harmony/, rcS.local also -> /etc/init.d/
  if [ -d "$_pkg/scripts" ]; then
    for _f in "$_pkg/scripts/"*; do
      [ -f "$_f" ] || continue
      # scripts/platform is the mark for the update.sh of 4.0.0 beta-2 and older, which installs
      # every file of scripts/ (a Hub that went back from v4-time64 with such a bundle kept the old mark).
      # Here the version record writes it, or rc.sh after a crossing.
      [ "${_f##*/}" = platform ] && continue
      pend_file "$_f" "/data/harmony/${_f##*/}" 755 || return 1
    done
    if [ -f "$_pkg/scripts/rcS.local" ]; then
      pend_file "$_pkg/scripts/rcS.local" /etc/init.d/rcS.local 755 || return 1
    fi
  fi
  # CA Bundle -> /data/harmony/cacert.pem
  if [ -f "$_pkg/config/cacert.pem" ]; then
    pend_file "$_pkg/config/cacert.pem" /data/harmony/cacert.pem 644 || return 1
  elif [ -f "$_pkg/cacert.pem" ]; then
    pend_file "$_pkg/cacert.pem" /data/harmony/cacert.pem 644 || return 1
  fi
  # B. Application binaries -> /data/harmony/bin/
  for _b in hub_util $BUNDLE_BINS; do
    _src="$_pkg/bin/$_b"
    if [ "$_b" = dropbearmulti ]; then
      [ -n "$STAGE" ] && continue
      # bin/dropbearmulti_ed25519: a name the update.sh of v2.5.3 and older does not install
      _src=$(pkg_dropbear "$_pkg")
      if [ -n "$_src" ] && ! has_ed25519_user_key; then
        # The package's SSH server takes Ed25519 user keys only: the current one stays, or the
        # next restart would lock root out
        echo "[!] dropbearmulti not updated: root's authorized_keys has no Ed25519 key (the new SSH server takes Ed25519 keys only)."
        continue
      fi
    fi
    if [ -n "$_src" ] && [ -f "$_src" ]; then
      if [ -n "$STAGE" ]; then
        install_file "$_src" "$STAGE/bin/$_b" 755 || return 1
        continue
      fi
      link_kept "$_src" "/data/harmony/bin/$_b" "$_pkg" && continue
      pend_file "$_src" "/data/harmony/bin/$_b" 755 || return 1
    fi
  done
  # Shared libraries for plugins (libbearssl.so.0) -> /data/harmony/lib/ (staged: $STAGE/lib/)
  _libdir=/data/harmony/lib
  [ -n "$STAGE" ] && _libdir="$STAGE/lib"
  for _f in "$_pkg/lib/"*; do
    [ -f "$_f" ] || continue
    mkdir -p "$_libdir" 2>/dev/null
    if [ -n "$STAGE" ]; then
      install_file "$_f" "$_libdir/${_f##*/}" 755 || return 1
    else
      pend_file "$_f" "$_libdir/${_f##*/}" 755 || return 1
    fi
  done
  # C. BusyBox -> /cache/bin/
  if [ -z "$STAGE" ] && [ -f "$_pkg/bin/busybox" ]; then
    pend_file "$_pkg/bin/busybox" /cache/bin/busybox 755 || return 1
  fi
  # F. Icons archive -> /cache/icons.tar.gz, or to the USB stick it was moved to
  # (best effort while the icons are on the stick: a full or failing stick does not stop the
  # update, and with the stick out nothing is copied)
  if [ -f "$_pkg/icons.tar.gz" ]; then
    _icons=$(icons_dest)
    if [ -z "$_icons" ]; then
      echo "[!] The USB stick with the icons is not mounted: icon archive not updated."
    elif [ "$_icons" = /cache/icons.tar.gz ]; then
      install_file "$_pkg/icons.tar.gz" "$_icons" 644 || return 1
    else
      install_file "$_pkg/icons.tar.gz" "$_icons" 644 || echo "[!] Could not write the icon archive to the USB stick; the old one stays."
    fi
  fi
  return 0
}

# JFFS2 cannot fill its last erase blocks: its garbage collection needs free blocks to rewrite
# the ones holding deleted data, and a write that leaves fewer fails with ENOSPC although df still
# shows free space (measured on a Hub during a crossing: 1112 KB free, about 1091 KB needed by the
# estimate, the stage write failed). Every room check keeps this much free beyond its estimate:
# four erase blocks of the partition (/proc/mtd, 64 KB blocks on the Hub: 256 KB).
flash_reserve_kb() {
  _fr=$(sed -n 's/^mtd[0-9]*: [0-9a-fA-F]* \([0-9a-fA-F]*\) "data"$/\1/p' /proc/mtd 2>/dev/null)
  _fr=$(printf '%d' "0x${_fr:-0}" 2>/dev/null)
  if [ "${_fr:-0}" -gt 0 ] 2>/dev/null; then echo $((_fr * 4 / 1024)); else echo 256; fi
}

# flash_free_kb PATH: the free KB of PATH's file system (df -P: one line per file system), or
# nothing when df cannot tell
flash_free_kb() {
  df -Pk "$1" 2>/dev/null | awk 'NR == 2 { print $4 }'
}

# The Hub's light while an update runs: red and green alternating rapidly (hub_led.h
# HUB_LED_ALT_FAST, 10) so nobody unplugs the Hub. /tmp/hub_led_busy keeps command-ack blinks off
# while the update owns the light. led_restore puts back hub_daemon's light, else the one before the
# update, else the colour of the led_mode setting (hub_led.h hub_led_mode_value), when the update
# stops without a restart. After a successful update the restarted hub_daemon sets it
# (apply_hub_settings); a reboot clears it. The codes: docs/HUB_LED.md.
HUB_LED_SYSFS=/sys/class/input/input0/led
HUB_LED_BUSY=/tmp/hub_led_busy
LED_UPDATING=
LED_BEFORE=
led_updating() {
  LED_UPDATING=1
  # the light as it was, for led_restore when no hub_daemon ran since the boot (rc.sh's rescue
  # shows 3); not the 10 of an update that was killed
  LED_BEFORE=$(cat "$HUB_LED_SYSFS" 2>/dev/null)
  [ "$LED_BEFORE" = 10 ] && LED_BEFORE=
  led_keep
}
# before each long step of the update: hub_daemon ignores a busy file older than 5 minutes
# (HUB_LED_BUSY_STALE_SEC), and the night window or led/set may then have changed the light, so
# 10 is written again. Not when the light shows it: a write would start its pattern over.
led_keep() {
  [ -n "$LED_UPDATING" ] || return 0
  touch "$HUB_LED_BUSY" 2>/dev/null
  [ -w "$HUB_LED_SYSFS" ] && [ "$(cat "$HUB_LED_SYSFS" 2>/dev/null)" != 10 ] && echo 10 > "$HUB_LED_SYSFS" 2>/dev/null
  return 0
}
led_restore() {
  LED_UPDATING=
  rm -f "$HUB_LED_BUSY" 2>/dev/null || true
  [ -w "$HUB_LED_SYSFS" ] || return 0
  # the light hub_daemon chose (hub_led.h HUB_LED_STEADY_FILE: off in the night window)
  _lv=$(cat /tmp/hub_led_steady 2>/dev/null)
  [ -n "$_lv" ] || _lv="$LED_BEFORE"
  case "$_lv" in [0-9]|1[0-5]) echo "$_lv" > "$HUB_LED_SYSFS" 2>/dev/null; return 0 ;; esac
  _lm=$(sed -n 's/.*"led_mode": *"\([^"]*\)".*/\1/p' /data/harmony/config/settings.json 2>/dev/null | awk 'NR == 1 { print tolower($0) }')
  case "$_lm" in off|always_off) _lv=0 ;; red) _lv=1 ;; amber|orange) _lv=5 ;; *) _lv=4 ;; esac
  echo "$_lv" > "$HUB_LED_SYSFS" 2>/dev/null
  return 0
}

# Plugin programs that wait in RAM while an update installs (plugins_to_ram), when that is what
# makes it fit on flash. Only a plugin's folder (/data/harmony/plugins/<id>: its program, replaced
# by every install anyway) moves; its state (/data/harmony/plugin-data/<id>: pairings, keys) and
# settings never do. PLUGIN_MARK, on flash, names each moved plugin and whether it ran ("<id> 1"),
# so plugins_back puts it back after the install, after a failed one, and at the next run when a
# run was killed. A Hub that restarted in between lost the RAM copy: the plugin is then reported to
# install again from the catalog, which keeps its state (only uninstall removes plugin-data).
PLUGIN_DIR=/data/harmony/plugins
PLUGIN_RAM=/tmp/ota_plugins
PLUGIN_MARK=/data/harmony/ota_plugins_moved
PLUGIN_RAM_SPARE_KB=8192

plugin_action() {
  $WGET -q -T 10 -O /dev/null --header "Content-Type: application/json" \
    --post-data "{\"id\":\"$1\",\"action\":\"$2\"}" "http://127.0.0.1:8089/api/plugins/action" 2>/dev/null
}

# plugin_runs ID: 0 when a process of plugin ID runs (hub_daemon gives each HARMONY_PLUGIN_ID)
plugin_runs() {
  for _pe in /proc/[0-9]*/environ; do
    [ -r "$_pe" ] || continue
    tr '\000' '\n' 2>/dev/null < "$_pe" | grep -qx "HARMONY_PLUGIN_ID=$1" && return 0
  done
  return 1
}

# ram_free_kb: the KB the system can still give (MemAvailable; MemFree plus Cached on a kernel
# without it)
ram_free_kb() {
  awk '/^MemAvailable:/ { a = $2 } /^MemFree:/ { f = $2 } /^Cached:/ { c = $2 }
       END { if (a != "") print a; else print f + c }' /proc/meminfo 2>/dev/null
}

# plugins_to_ram NEED_KB: moves the largest plugin folders to RAM until they free NEED_KB on flash;
# 0 when moved. Nothing moves when all of them would not free enough, when RAM cannot hold them
# with PLUGIN_RAM_SPARE_KB to spare, or when one does not stop (its files stay in use). A failure
# half way puts back what moved.
plugins_to_ram() {
  _pt_need=$1
  case "$_pt_need" in ''|*[!0-9]*) return 1 ;; esac
  [ -d "$PLUGIN_DIR" ] || return 1
  _pt_sum=0
  _pt_ids=""
  for _pt_e in $(for _pt_d in "$PLUGIN_DIR"/*; do
                   [ -d "$_pt_d" ] && [ ! -L "$_pt_d" ] || continue
                   _pt_k=$(du -sk "$_pt_d" 2>/dev/null | awk '{ print $1 }')
                   case "$_pt_k" in (''|*[!0-9]*) continue ;; esac
                   echo "$_pt_k:${_pt_d##*/}"
                 done | sort -rn); do
    [ "$_pt_sum" -ge "$_pt_need" ] && break
    _pt_sum=$((_pt_sum + ${_pt_e%%:*}))
    _pt_ids="$_pt_ids ${_pt_e#*:}"
  done
  [ -n "$_pt_ids" ] && [ "$_pt_sum" -ge "$_pt_need" ] || return 1
  _pt_ram=$(ram_free_kb)
  case "$_pt_ram" in ''|*[!0-9]*) return 1 ;; esac
  [ "$_pt_ram" -ge $((_pt_sum + PLUGIN_RAM_SPARE_KB)) ] || return 1
  mkdir -p "$PLUGIN_RAM" 2>/dev/null || return 1
  for _pt_id in $_pt_ids; do
    _pt_run=0
    if plugin_runs "$_pt_id"; then
      _pt_run=1
      plugin_action "$_pt_id" stop
      _pt_i=0
      while plugin_runs "$_pt_id" && [ $_pt_i -lt 15 ]; do sleep 1; _pt_i=$((_pt_i + 1)); done
      if plugin_runs "$_pt_id"; then
        echo "[!] Plugin $_pt_id did not stop: it stays on flash."
        plugin_action "$_pt_id" start
        plugins_back
        return 1
      fi
    fi
    rm -rf "${PLUGIN_RAM:?}/$_pt_id" 2>/dev/null
    if ! cp -a "$PLUGIN_DIR/$_pt_id" "$PLUGIN_RAM/$_pt_id" 2>/dev/null || \
       ! echo "$_pt_id $_pt_run" >> "$PLUGIN_MARK" 2>/dev/null; then
      rm -rf "${PLUGIN_RAM:?}/$_pt_id" 2>/dev/null
      if [ "$_pt_run" = 1 ]; then
        rm -f "/tmp/plugins/$_pt_id.stopped" 2>/dev/null
        plugin_action "$_pt_id" start
      fi
      plugins_back
      return 1
    fi
    rm -rf "${PLUGIN_DIR:?}/$_pt_id" 2>/dev/null
    echo "[*] To make room on flash, the program of plugin $_pt_id waits in RAM during the update (its settings and pairings stay on flash)."
  done
  return 0
}

# plugins_back: puts the plugins PLUGIN_MARK names back from RAM and starts the ones that ran.
# One that does not fit stays in RAM and named, for the next call or run; one whose RAM copy is
# gone (the Hub restarted) is reported, its state kept. 1 while one waits in RAM.
plugins_back() {
  [ -f "$PLUGIN_MARK" ] || return 0
  _pb_left=""
  while read -r _pb_id _pb_run; do
    case "$_pb_id" in ''|*/*|.*) continue ;; esac
    if [ -d "$PLUGIN_DIR/$_pb_id" ]; then
      :
    elif [ -d "$PLUGIN_RAM/$_pb_id" ]; then
      rm -rf "$PLUGIN_DIR/.$_pb_id.back" 2>/dev/null
      if cp -a "$PLUGIN_RAM/$_pb_id" "$PLUGIN_DIR/.$_pb_id.back" 2>/dev/null && \
         mv "$PLUGIN_DIR/.$_pb_id.back" "$PLUGIN_DIR/$_pb_id" 2>/dev/null; then
        rm -rf "${PLUGIN_RAM:?}/$_pb_id" 2>/dev/null
        echo "[+] Plugin $_pb_id is back on flash."
      else
        rm -rf "$PLUGIN_DIR/.$_pb_id.back" 2>/dev/null
        echo "[!] Plugin $_pb_id could not go back on flash (full?): it waits in RAM until the next update run. Its settings and pairings are kept; installing it again from the plugin catalog also brings it back."
        _pb_left="$_pb_left$_pb_id $_pb_run
"
        continue
      fi
    else
      echo "[!] Plugin $_pb_id was not put back after an update that was cut (the Hub restarted). Its settings and pairings are kept: install it again from the plugin catalog."
      continue
    fi
    if [ "$_pb_run" = 1 ]; then
      rm -f "/tmp/plugins/$_pb_id.stopped" 2>/dev/null
      plugin_action "$_pb_id" start
    fi
  done < "$PLUGIN_MARK"
  if [ -n "$_pb_left" ]; then
    printf '%s' "$_pb_left" > "$PLUGIN_MARK.new" 2>/dev/null && mv -f "$PLUGIN_MARK.new" "$PLUGIN_MARK" 2>/dev/null
    return 1
  fi
  rm -f "$PLUGIN_MARK" 2>/dev/null
  rmdir "$PLUGIN_RAM" 2>/dev/null
  return 0
}

# prune_www: the web UI files no page loads (bundles of earlier versions: each install brings new
# hashed names, and build/deploy_hub.py and earlier releases left the old ones). Kept: what
# index.html names, and what the bundles it names name (their lazy chunks, the wasm). Not when
# index.html cannot be read (nothing is known to be unused then).
prune_www() {
  _pw=/cache/www/assets
  [ -d "$_pw" ] || return 0
  _pw_t=/tmp/prune_www.$$
  if [ -f /cache/www/index.html.gz ]; then
    gzip -dc /cache/www/index.html.gz > "$_pw_t" 2>/dev/null
  elif [ -f /cache/www/index.html ]; then
    cat /cache/www/index.html > "$_pw_t"
  fi
  # nothing is known to be unused without the page that loads them
  if ! grep -q 'assets/' "$_pw_t" 2>/dev/null; then
    rm -f "$_pw_t"
    return 0
  fi
  # the bundles the page names, and what they name (index-*.js loads web-*.js lazily)
  for _pw_n in $(grep -o 'assets/[A-Za-z0-9_.-]*' "$_pw_t" | sed 's|^assets/||' | sort -u); do
    case "$_pw_n" in index-*.js|index-*.css) ;; *) continue ;; esac
    if [ -f "$_pw/$_pw_n.gz" ]; then gzip -dc "$_pw/$_pw_n.gz" >> "$_pw_t" 2>/dev/null
    elif [ -f "$_pw/$_pw_n" ]; then cat "$_pw/$_pw_n" >> "$_pw_t"
    fi
  done
  _pw_freed=0
  for _pw_c in "$_pw"/index-*.js* "$_pw"/web-*.js* "$_pw"/index-*.css*; do
    [ -f "$_pw_c" ] || continue
    _pw_n=${_pw_c##*/}
    grep -qF "${_pw_n%.gz}" "$_pw_t" && continue
    _pw_freed=$((_pw_freed + $(wc -c < "$_pw_c")))
    rm -f "$_pw_c"
  done
  rm -f "$_pw_t"
  [ "$_pw_freed" -gt 0 ] && echo "[*] Removed web UI files no page loads ($((_pw_freed / 1024)) KB)."
  return 0
}

# drop_icons FREE NEED: removes the icon archive when that is what makes an update fit (FREE KB
# free plus what the archive takes reach NEED KB); 0 when removed. Never for an update that would
# not fit anyway: its refusal changes nothing.
# The archive holds Logitech's icons, so no update source publishes it: build/deploy_hub.py
# builds it on the PC from the official remote firmware and copies it to a Hub that lacks it.
# Meanwhile the web UIs show the devices and activities without their stock icons.
drop_icons() {
  _di=$(icons_dest)
  [ -n "$_di" ] && [ -f "$_di" ] && [ ! -L "$_di" ] || return 1
  case "$1" in ''|*[!0-9]*) return 1 ;; esac
  case "$2" in ''|*[!0-9]*) return 1 ;; esac
  flash_bytes "$_di" || return 1
  [ $(( $1 + _fb_bytes / 1024 )) -ge "$2" ] || return 1
  rm -f "$_di" 2>/dev/null || return 1
  [ -L /data/harmony/icons.tar.gz ] && rm -f /data/harmony/icons.tar.gz 2>/dev/null
  echo "[!] Not enough room on flash: the icon archive ($_di) was removed for this update. To put it back, run build/deploy_hub.py from a PC once there is room (it builds the archive from the official remote firmware), for example after moving the data to a USB stick."
  return 0
}

# www_room_bytes PKGWWW [over]: the bytes the web UI install (do_apply step E) adds to /cache/www,
# from file sizes: each package file adds its size less that of the installed file it replaces, and
# the old hashed bundles, assets/icons and the new app's folder (app/) that step E removes first
# count as freed when the package does not bring them back. So an unchanged web UI adds 0 (du
# compared 4 KB pages in /tmp with 512-byte blocks on JFFS2: 24 KB of growth for the same files).
# "over": unpacked over the installed files with nothing removed first (the modular fallback's
# www.tar.gz). A failed size check returns status 1 with no output. Never count space
# reclaimed from installed files unless the entire measurement succeeds.
www_room_bytes() {
  {
    (cd "$1" && find . -type f) | while read -r _wf; do
      _wf=${_wf#./}
      _wo=0
      if [ -f "/cache/www/$_wf" ]; then
        _wo=$(wc -c < "/cache/www/$_wf") || { echo x; continue; }
        _wo=${_wo##* }
        case "$_wo" in ''|*[!0-9]*) echo x; continue ;; esac
      fi
      _wn=$(wc -c < "$1/$_wf") || { echo x; continue; }
      _wn=${_wn##* }
      case "$_wn" in ''|*[!0-9]*) echo x; continue ;; esac
      echo $(( _wn - _wo ))
    done
    if [ "$2" != over ]; then
      for _wf in /cache/www/assets/index-*.js* /cache/www/assets/web-*.js* /cache/www/assets/index-*.css*; do
        [ -f "$_wf" ] && [ ! -e "$1/assets/${_wf##*/}" ] || continue
        _ws=$(wc -c < "$_wf") || { echo x; continue; }
        _ws=${_ws##* }
        case "$_ws" in ''|*[!0-9]*) echo x; continue ;; esac
        echo $(( 0 - _ws ))
      done
      [ -d /cache/www/assets/icons ] && (cd /cache/www/assets/icons && find . -type f) | while read -r _wf; do
        _wf=${_wf#./}
        [ -e "$1/assets/icons/$_wf" ] && continue
        _ws=$(wc -c < "/cache/www/assets/icons/$_wf") || { echo x; continue; }
        _ws=${_ws##* }
        case "$_ws" in ''|*[!0-9]*) echo x; continue ;; esac
        echo $(( 0 - _ws ))
      done
      [ -d /cache/www/app ] && (cd /cache/www/app && find . -type f) | while read -r _wf; do
        _wf=${_wf#./}
        [ -e "$1/app/$_wf" ] && continue
        _ws=$(wc -c < "/cache/www/app/$_wf") || { echo x; continue; }
        _ws=${_ws##* }
        case "$_ws" in ''|*[!0-9]*) echo x; continue ;; esac
        echo $(( 0 - _ws ))
      done
    fi
  } | awk '$1 !~ /^-?[0-9]+$/ { bad = 1 } { s += $1 } END { if (bad) exit 1; print s + 0 }'
}

# flash_bytes FILE sets _fb_bytes to what FILE takes on JFFS2, which compresses each 4 KB block with zlib: its
# gzip size and a quarter (the 4 KB blocks compress worse than the whole file: measured on a Hub,
# the programs took 1.0 to 1.21 times their gzip size), plus 128 bytes of node headers, at most
# its size (a file that does not compress, such as the icon archive). Its size when gzip fails.
# Returns 1 when a size cannot be read.
flash_bytes() {
  _fb_raw=$(wc -c < "$1") || return 1
  _fb_bytes=${_fb_raw##* }
  case "$_fb_bytes" in ''|*[!0-9]*) return 1 ;; esac
  _fb_gz=$(gzip -c "$1" 2>/dev/null | wc -c)
  _fb_gz=${_fb_gz##* }
  case "$_fb_gz" in ''|*[!0-9]*|0) return 0 ;; esac
  _fb_est=$((_fb_gz + _fb_gz / 4 + 128))
  if [ "$_fb_est" -lt "$_fb_bytes" ]; then _fb_bytes=$_fb_est; fi
}

# install_room_kb PKG sets _irk_kb to the KB the package install needs on flash beyond what is there, walking
# the files in the order install_bundle writes them, with write_new's own rules: a file that is
# already installed (same MD5, not a link) is skipped and needs nothing, and so is a link that
# stays (link_kept: applet links); any other destination that is a link gets
# a full copy (the Linux 6.18 root file system's dropbearmulti, a different build from the
# package's); any other file needs its new copy beside the old one, which stays until all of them
# are written (switch_files). Only the icon archive is replaced at once, last.
# The result is the highest point reached (what the files before it added, plus the new copy),
# plus what the web UI adds, plus 64 KB (0 when nothing is written). Each file counts with its
# compressed size on flash (flash_bytes): a crossing stages every program a second time beside the
# root file system copy, and raw sizes (about twice as much) refused it on a Hub with a normal set
# of icons. An icon archive that shrinks is not counted back. PART (data or cache) counts only the
# files that go to that partition (/cache: BusyBox, the icon archive, the web UI; /data: the
# rest); without it, all of them (one partition: the Linux 6.18 layout). MODE "over": the web UI
# is unpacked over the old one (www_room_bytes). install_room_check uses it. Returns 1 when a
# size cannot be read. Run it in a subshell (room_need_kb is): it sets the walk's variables in
# the caller's shell.
install_room_kb() {
  _irk_pkg="$1"
  _irk_part="$2"
  _irk_mode="$3"
  # A single subshell (room_need_kb) isolates the walk. On a 32 MB Hub avoid
  # keeping two more shells resident for every gzip | wc during a crossing.
  _irk_failed=
  _irk() {
    [ -z "$_irk_failed" ] || return 1
    [ -f "$1" ] || return 0
    case "$2" in /cache/*) _p=cache ;; *) _p=data ;; esac
    [ -z "$_irk_part" ] || [ "$_irk_part" = "$_p" ] || return 0
    _o=0
    # "gone": the installed file counts as removed (ICONS_GONE, the icon archive)
    if [ "$3" != gone ] && [ -f "$2" ] && [ ! -L "$2" ]; then
      _irk_old=$(file_md5 "$2")
      [ -n "$_irk_old" ] && [ "$_irk_old" = "$(file_md5 "$1")" ] && return 0
      if [ "$2" = /cache/icons.tar.gz ]; then
        flash_bytes "$2" || { _irk_failed=1; return 1; }
        _o=$_fb_bytes
      fi
    fi
    flash_bytes "$1" || { _irk_failed=1; return 1; }
    _n=$_fb_bytes
    [ $((_grow + _n)) -gt "$_peak" ] && _peak=$((_grow + _n))
    [ "$_n" -gt "$_o" ] && _grow=$((_grow + _n - _o))
    return 0
  }
  _grow=0
  _peak=0
  for _f in "$_irk_pkg/scripts/"*; do [ "${_f##*/}" = platform ] || _irk "$_f" "/data/harmony/${_f##*/}"; done
  _irk "$_irk_pkg/scripts/rcS.local" /etc/init.d/rcS.local
  if [ -f "$_irk_pkg/config/cacert.pem" ]; then
    _irk "$_irk_pkg/config/cacert.pem" /data/harmony/cacert.pem
  else
    _irk "$_irk_pkg/cacert.pem" /data/harmony/cacert.pem
  fi
  for _b in hub_util $BUNDLE_BINS; do
    _src="$_irk_pkg/bin/$_b"
    if [ "$_b" = dropbearmulti ]; then
      [ -n "$STAGE" ] && continue
      _src=$(pkg_dropbear "$_irk_pkg")
      [ -n "$_src" ] && ! has_ed25519_user_key && continue
    fi
    if [ -n "$STAGE" ]; then
      _irk "$_src" "$STAGE/bin/$_b"
      continue
    fi
    [ -n "$_src" ] && ! link_kept "$_src" "/data/harmony/bin/$_b" "$_irk_pkg" && _irk "$_src" "/data/harmony/bin/$_b"
  done
  if [ -n "$STAGE" ]; then
    for _f in "$_irk_pkg/lib/"*; do _irk "$_f" "$STAGE/lib/${_f##*/}"; done
  else
    for _f in "$_irk_pkg/lib/"*; do _irk "$_f" "/data/harmony/lib/${_f##*/}"; done
    _irk "$_irk_pkg/bin/busybox" /cache/bin/busybox
  fi
  [ "$(icons_dest)" = /cache/icons.tar.gz ] && _irk "$_irk_pkg/icons.tar.gz" /cache/icons.tar.gz ${ICONS_GONE:+gone}
  [ -z "$_irk_failed" ] || return 1
  if [ -d "$_irk_pkg/www" ] && [ "$_irk_part" != data ]; then
    _w=$(www_room_bytes "$_irk_pkg/www" "$_irk_mode") || return 1
    case "${_w#-}" in ''|*[!0-9]*) return 1 ;; esac
    if [ "$_w" -gt 0 ]; then
      _grow=$((_grow + _w))
      [ "$_grow" -gt "$_peak" ] && _peak=$_grow
    fi
  fi
  # nothing to write needs nothing (a partition the package does not change)
  if [ "$_peak" -gt 0 ]; then _irk_kb=$(( _peak / 1024 + 64 )); else _irk_kb=0; fi
}

# install_room_check PKG [over]: 0 when the package fits on flash beside what is installed,
# checked for each partition before anything is written: /data and /cache when the flash has a
# "cache" partition (the stock layout, also under Linux 6.18 before the install tool merged it),
# else one data partition (the Linux 6.18 layout: / is an overlay on it and /cache a bind mount of
# its cache/, so df names differ for the same flash). 1 with one "[-]" line naming the partition,
# the KB needed and free, and the largest entries a user may remove (room_hint). A free space that
# df cannot tell is not checked (the stock BusyBox has no df). df -P: without it BusyBox puts a
# device name longer than 20 characters on a line of its own, and line 2 holds no numbers. Files
# already installed need nothing (install_room_kb), so a Hub that stopped part way through the
# same version passes when the rest fits. "over": the modular fallback (www_room_bytes).
# K6_DEFER_KB: the root file system image kernel6_fetch left in RAM (it fits only without the icon
# archive), counted on the one partition and copied by kernel6_store after this check. KPKG_KB:
# the kernel module packages that go with it, not stored yet either (kpkg_plan; 0 when
# kernel6_fetch stored them: df then counts them). The icon
# archive goes only when the estimate made as if it were gone (ICONS_GONE: a package that brings
# its own archive then needs all of it) fits, so an update that does not fit anyway removes nothing.
room_need_kb() {
  _irk_kb=
  install_room_kb "$1" "$2" "$3" || return 1
  case "$_irk_kb" in ''|*[!0-9]*) return 1 ;; esac
  _rn=$_irk_kb
  [ -z "$2" ] && _rn=$((_rn + ${K6_DEFER_KB:-0} + ${KPKG_KB:-0}))
  if [ "$_rn" -gt 0 ]; then
    _fr=$(flash_reserve_kb) || return 1
    case "$_fr" in ''|*[!0-9]*) return 1 ;; esac
    _rn=$((_rn + _fr))
  fi
  echo "$_rn"
}
install_room_check() {
  _rc_pkg="$1"
  _rc_mode="$2"
  _rc_d=$(df -Pk /data/harmony 2>/dev/null | awk 'NR == 2 { print $4 }')
  # NAME PART FREE
  if grep -q '"cache"' /proc/mtd 2>/dev/null; then
    _rc_c=$(df -Pk /cache/bin 2>/dev/null | awk 'NR == 2 { print $4 }')
    set -- /data data "$_rc_d" /cache cache "$_rc_c"
  else
    set -- flash "" "$_rc_d"
  fi
  while [ $# -ge 3 ]; do
    _rc_name="$1"; _rc_part="$2"; _rc_free="$3"
    shift 3
    case "$_rc_free" in ''|*[!0-9]*) echo "[!] Free space on $_rc_name unknown: not checked."; continue ;; esac
    _rc_need=$(room_need_kb "$_rc_pkg" "$_rc_part" "$_rc_mode")
    case "$_rc_need" in ''|*[!0-9]*) echo "[-] Could not measure the flash space the update needs. Nothing was changed: restart the Hub and run the update again."; return 1 ;; esac
    [ "$_rc_free" -ge "$_rc_need" ] && continue
    # the icon archive is the last thing that goes (on /cache: the one partition, or cache), and
    # only when the update then fits (drop_icons: free plus the archive against the estimate
    # without it)
    _rc_di=$(icons_dest)
    if [ "$_rc_part" != data ] && [ -n "$_rc_di" ] && [ -f "$_rc_di" ] && [ ! -L "$_rc_di" ]; then
      _rc_without=$(ICONS_GONE=1 room_need_kb "$_rc_pkg" "$_rc_part" "$_rc_mode")
      case "$_rc_without" in ''|*[!0-9]*) echo "[-] Could not measure the flash space the update needs. Nothing was changed: restart the Hub and run the update again."; return 1 ;; esac
      if drop_icons "$_rc_free" "$_rc_without"; then
        _rc_free=$(flash_free_kb "$([ "$_rc_part" = cache ] && echo /cache/bin || echo /data/harmony)")
        _rc_need=$(room_need_kb "$_rc_pkg" "$_rc_part" "$_rc_mode")
        case "$_rc_free" in ''|*[!0-9]*) continue ;; esac
        case "$_rc_need" in ''|*[!0-9]*) echo "[-] Could not measure the flash space the update needs. The icon archive was removed (see above); nothing else was changed. Restart the Hub and run the update again."; return 1 ;; esac
        [ "$_rc_free" -ge "$_rc_need" ] && continue
      fi
    fi
    # then the plugin programs, to RAM for the install (plugins_to_ram: their state stays), when
    # that makes the update fit; a refusal puts them back first, so it changes nothing
    if [ "$_rc_part" != cache ] && plugins_to_ram $((_rc_need - _rc_free)); then
      _rc_free=$(flash_free_kb /data/harmony)
      case "$_rc_free" in ''|*[!0-9]*) _rc_free=0 ;; esac
      [ "$_rc_free" -ge "$_rc_need" ] && continue
      plugins_back
      _rc_free=$(flash_free_kb /data/harmony)
    fi
    _rc_big=$(room_hint "$_rc_part")
    echo "[-] The update needs about ${_rc_need} KB on ${_rc_name} and ${_rc_free} KB are free. Nothing was changed: free at least $((_rc_need - _rc_free)) KB on ${_rc_name}${_rc_big:+ (largest you can remove: $_rc_big)} and run the update again.$([ "$_rc_part" = data ] || kpkg_hint)"
    return 1
  done
  return 0
}

# room_hint PART: what the refusal of install_room_check names as removable on PART (data, cache,
# or both when empty): the three largest entries of at least 64 KB, "A 900 KB, B 120 KB", or
# nothing. Plugins, their data and custom icons, and what else is in /data and /cache: not the
# firmware's own files (the binaries, scripts and configuration in /data/harmony, BusyBox, the web
# UI, the icon archive, the kernel modules, the Linux 6.18 rescue boot in /cache/kernel6), the
# copies a factory reset restores (/data/stock_backup, /data/luaworks), the stock Logitech files
# (/data/resources: the stock configuration import reads them, and they may be the only copy) or
# the SSH server of the USB root tool (/data/dropbearmulti).
room_hint() {
  _rh=""
  if [ "$1" != cache ]; then
    for _e in /data/*; do
      case "${_e##*/}" in harmony|dropbearmulti|stock_backup|luaworks|resources|bin|kernel6|upper|work|lost+found) continue ;; esac
      _rh="$_rh $_e"
    done
    _rh="$_rh /data/harmony/plugins/* /data/harmony/plugin-data/* /data/harmony/custom_icons"
  fi
  if [ "$1" != data ]; then
    for _e in /cache/*; do
      case "${_e##*/}" in bin|www|icons.tar.gz|kernel6|modules|lost+found) continue ;; esac
      _rh="$_rh $_e"
    done
  fi
  # (du with no name would measure the current directory)
  [ -n "$_rh" ] || return 0
  # shellcheck disable=SC2086
  du -sk $_rh 2>/dev/null | sort -rn | awk '$1 >= 64 && n < 3 { printf "%s%s %s KB", (n++ ? ", " : ""), $2, $1 }'
}

# Where the icon archive goes: /cache (on the USB stick when the Hub keeps its data and cache
# there: build/kernel6/usb_storage.sh)
icons_dest() {
  echo /cache/icons.tar.gz
}

# The helpers built into hub_util are symlinks to it
link_hub_util() {
  for _app in hub_sntp; do
    [ -f "/data/harmony/bin/$_app" ] && [ ! -L "/data/harmony/bin/$_app" ] && rm -f "/data/harmony/bin/$_app" 2>/dev/null || true
    ln -sf /data/harmony/bin/hub_util "/data/harmony/bin/$_app" 2>/dev/null || true
  done
  rm -f /data/harmony/bin/hub_sync /data/harmony/bin/sync /cache/bin/sync \
        /data/harmony/bin/mknod /data/harmony/bin/register_ehci /data/harmony/bin/eth_fix 2>/dev/null || true
}

# The package's SSH server: bin/dropbearmulti_ed25519, or bin/dropbearmulti of an older package
pkg_dropbear() {
  if [ -f "$1/bin/dropbearmulti_ed25519" ]; then
    echo "$1/bin/dropbearmulti_ed25519"
  elif [ -f "$1/bin/dropbearmulti" ]; then
    echo "$1/bin/dropbearmulti"
  fi
}

# Root's authorized_keys (dropbear reads the one in root's home) holds an Ed25519 key line in the
# shape dropbear reads: the key type at the very start of the line, or after one options field and
# one blank (blanks before the options are allowed; option names are not checked), then one space
# and the whole 68-character key blob, then a space or the end of the line. Not a comment, not a
# key whose first word is another key type, not a cut or joined key, not "ssh-ed25519" in another
# key's comment. The same patterns are in build/deploy_hub.py (ED25519_KEY_SKIP,
# ED25519_KEY_LINE); stock BusyBox 1.13.4 grep.
has_ed25519_user_key() {
  _home=$(awk -F: '$1=="root"{print $6}' /etc/passwd 2>/dev/null)
  _ak="${_home:-/home/root}/.ssh/authorized_keys"
  [ -f "$_ak" ] || return 1
  grep -v '^[[:blank:]]*#' "$_ak" 2>/dev/null |
    grep -v '^[[:blank:]]*\(ssh-\|ecdsa-\|sk-\)[^[:blank:]]*[[:blank:]]ssh-ed25519 ' |
    grep -q '^\([[:blank:]]*\([^[:blank:]"]\|"[^"]*"\)\{1,\}[[:blank:]]\)\{0,1\}ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI[A-Za-z0-9+/]\{43\}\( \|$\)'
}

# link_dropbear [PKG_BINARY]: the multi-call links. Given the package's dropbearmulti (checked
# against the signed manifest), the old copies of the USB root tool and of the serial guide go
# once the installed copy is that binary.
link_dropbear() {
  if [ -s /data/harmony/bin/dropbearmulti ] && [ -x /data/harmony/bin/dropbearmulti ]; then
    for _app in dropbear dropbearkey scp; do
      [ -f "/data/harmony/bin/$_app" ] && [ ! -L "/data/harmony/bin/$_app" ] && rm -f "/data/harmony/bin/$_app" 2>/dev/null || true
      ln -sf /data/harmony/bin/dropbearmulti "/data/harmony/bin/$_app" 2>/dev/null || true
    done
    for _app in dropbearkey scp; do
      ln -sf /data/harmony/bin/dropbearmulti "/usr/sbin/$_app" 2>/dev/null || true
    done
    # the server has no client: the dbclient links of older installs go
    for _l in /data/harmony/bin/dbclient /usr/sbin/dbclient; do
      [ -L "$_l" ] && rm -f "$_l" 2>/dev/null
    done
    _harm_m=$(md5sum /data/harmony/bin/dropbearmulti 2>/dev/null | awk '{print $1}')
    _data_m=$(md5sum /data/dropbearmulti 2>/dev/null | awk '{print $1}')
    _pkg_m=""
    [ -n "$1" ] && [ -f "$1" ] && _pkg_m=$(md5sum "$1" 2>/dev/null | awk '{print $1}')
    # only beside a copy of its own: a link kept by install_bundle (link_kept) may point to one of
    # them (/usr/sbin/dropbearmulti of the Linux 6.18 root file system, build/kernel6/rc.sh)
    if [ -n "$_harm_m" ] && [ ! -L /data/harmony/bin/dropbearmulti ] && \
       { [ "$_harm_m" = "$_data_m" ] || [ "$_harm_m" = "$_pkg_m" ]; }; then
      rm -f /data/dropbearmulti /usr/sbin/dropbearmulti 2>/dev/null || true
    fi
    # the server loads only an Ed25519 host key: made now, not at the first login (-R). An empty
    # file is removed first: dropbearkey answers "File exists" and the server exits on it.
    [ -f /etc/dropbear/dropbear_ed25519_host_key ] && [ ! -s /etc/dropbear/dropbear_ed25519_host_key ] && \
      rm -f /etc/dropbear/dropbear_ed25519_host_key
    [ -s /etc/dropbear/dropbear_ed25519_host_key ] || \
      /data/harmony/bin/dropbearmulti dropbearkey -t ed25519 -f /etc/dropbear/dropbear_ed25519_host_key >/dev/null 2>&1 || true
  fi
}

get_local_version() {
  local v=""
  if [ -f /data/harmony/VERSION ]; then
    v=$(cat /data/harmony/VERSION | tr -d '\r\n ')
  elif [ -f /etc/harmony_version ]; then
    v=$(cat /etc/harmony_version | tr -d '\r\n ')
  fi
  # If hub_daemon binary is installed, this Hub is running Harmony-NG v2+.
  # Heal any missing or stale 1.x version artifact.
  local maj=$(echo "$v" | cut -d. -f1)
  if [ -x /data/harmony/bin/hub_daemon ] && { [ -z "$v" ] || [ "$maj" = "1" ]; }; then
    v="2.0.0"
    echo "$v" > /data/harmony/VERSION 2>/dev/null || true
  fi
  echo "${v:-2.0.0}"
}

# is_version_newer A B: A is newer than B, every field compared as a number (a missing field is 0):
# 4.0.0 < 4.0.0.57 < 4.0.0.58 < 4.0.1 (a development build has a fourth field)
is_version_newer() {
  awk -v r="$1" -v l="$2" '
  BEGIN {
    sub(/^[vV]/, "", r);
    sub(/^[vV]/, "", l);
    nr = split(r, ra, ".");
    nl = split(l, la, ".");
    n = nr > nl ? nr : nl;
    for (i = 1; i <= n; i++) {
      rv = ra[i] + 0;
      lv = la[i] + 0;
      if (rv > lv) exit 0;
      if (rv < lv) exit 1;
    }
    exit 1;
  }'
}

# Fields of a plain version (digits and dots, an optional leading v); 0 when it is not one
version_fields() {
  case "${1#v}" in
    ""|.*|*.|*..*|*[!0-9.]*) echo 0 ;;
    *) echo "${1#v}" | awk -F. '{print NF}' ;;
  esac
}

# The offer rule of payload/source/ota_channel.h (ota_offer_rule), for the Hub's channel: prints
# "newer", "return" (back from a development build to the release of its base, or a newer one, on
# stable or beta), "switch" (a build of the development channel chosen right after the change:
# the marker names it; any other version) or nothing.
offer_rule() {
  _ocand="${1#v}"
  _oinst="${2#v}"
  [ "$(version_fields "$_ocand")" -gt 0 ] || return 0
  if [ "$(version_fields "$_oinst")" = 0 ] || is_version_newer "$_ocand" "$_oinst"; then
    echo newer
    return 0
  fi
  if [ "$(version_fields "$_oinst")" -ge 4 ] && { [ "$CHANNEL_KIND" = stable ] || [ "$CHANNEL_KIND" = beta ]; } && \
     [ "$(version_fields "$_ocand")" -le 3 ] && \
     ! is_version_newer "$(echo "$_oinst" | cut -d. -f1-3)" "$_ocand"; then
    echo return
    return 0
  fi
  if [ "$DEV_CHANNEL" = 1 ] && [ "$DEV_SWITCH" = 1 ] && is_version_newer "$_oinst" "$_ocand"; then
    echo switch
  fi
  return 0
}

# The commit of the installed development build of this channel (installed_build, written from
# its signed manifest by do_apply; hub_daemon reads it too), "" when not known
installed_build_sha() {
  _ib=/data/harmony/installed_build
  [ -f "$_ib" ] || return 0
  _ibsha=$(sed -n 's/^sha=//p' "$_ib")
  case "$_ibsha" in *[!0-9a-f]*|"") return 0 ;; esac
  [ ${#_ibsha} -eq 40 ] || return 0
  [ "$(sed -n 's/^channel=//p' "$_ib")" = "$UPDATE_CHANNEL" ] || return 0
  _ibver=$(sed -n 's/^version=//p' "$_ib")
  [ "${_ibver#v}" = "${LOCAL_VER#v}" ] || return 0
  echo "$_ibsha"
}

# The page of the channel's builds: a pull request, main's commits (no release tag), or for a
# branch the commit of the installed build of that branch, else the branch list (the channel
# value is the folder, "/" as "-": not a branch name GitHub knows)
dev_channel_url() {
  case "$UPDATE_CHANNEL" in
    pr:*) echo "https://github.com/Harmony-NG/harmony-ng/pull/${UPDATE_CHANNEL#pr:}" ;;
    branch:*)
      _bsha=$(installed_build_sha)
      if [ -n "$_bsha" ]; then
        echo "https://github.com/Harmony-NG/harmony-ng/commit/$_bsha"
      else
        echo "https://github.com/Harmony-NG/harmony-ng/branches"
      fi ;;
    *) echo "https://github.com/Harmony-NG/harmony-ng/commits/main" ;;
  esac
}

# source_version URL [quick|follow]: the release the source's VERSION file names, "" when it
# cannot be read (v2 checks v2/VERSION first). quick: v2/VERSION once, then the plain VERSION
# once (an official branch that is only compared: a missing branch must not cost the retries and
# their waits). follow: the same with a second try of v2/VERSION (the official branch the Hub
# follows: one failed read must not move a beta Hub to the stable branch). A v4 branch has only
# the plain VERSION (scripts/publish_ota.py); on a v3 branch it says 1.14.0 (for 1.x Hubs), which
# matches no 2.x or newer Hub.
source_version() {
  _sv=""
  if [ "$2" = quick ] || [ "$2" = follow ]; then
    _tries=1
    [ "$2" = follow ] && _tries=2
    { download_retry "$1/v2/VERSION?_=${TIMESTAMP}" /tmp/ota_ver.$$ 8 $_tries || \
      download_retry "$1/VERSION?_=${TIMESTAMP}" /tmp/ota_ver.$$ 8 1; } && _sv=$(cat /tmp/ota_ver.$$ | tr -d '\r\n v')
  elif download_retry "$1/v2/VERSION?_=${TIMESTAMP}" /tmp/ota_ver.$$ 8 2 || \
     download_retry "$1/VERSION_V2?_=${TIMESTAMP}" /tmp/ota_ver.$$ 8 2 || \
     download_retry "$1/VERSION?_=${TIMESTAMP}" /tmp/ota_ver.$$ 8 3; then
    _sv=$(cat /tmp/ota_ver.$$ | tr -d '\r\n v')
  fi
  rm -f /tmp/ota_ver.$$ 2>/dev/null
  echo "$_sv"
}

# The two official branches. A Hub on beta follows whichever holds the newer release: ota-beta
# may not exist yet, and a full release goes to the stable branch only. fetch-remote-ota and repair-tls want
# the files of the Hub's own version, which after a channel switch can be on the other branch.
# PICKED_VER: the version read for the branch kept (do_check does not read it again).
PICKED_REPO=""
PICKED_VER=""
pick_official_branch() {
  [ "$REPO" = "$OTA_STABLE" ] || [ "$REPO" = "$OTA_BETA" ] || return 0
  case "$CMD" in
    fetch-remote|fetch-remote-ota|repair-tls)
      _own=$(get_local_version)
      _other="$OTA_STABLE"
      [ "$REPO" = "$OTA_STABLE" ] && _other="$OTA_BETA"
      # the branch the Hub follows gets the second try, as in check and apply: one failed read
      # must not move it to the other branch; that one is only compared (one try each)
      if [ "$(source_version "$REPO" follow)" != "${_own#v}" ] && [ "$(source_version "$_other" quick)" = "${_own#v}" ]; then
        REPO="$_other"
      fi
      ;;
    check|apply)
      [ "$REPO" = "$OTA_BETA" ] || return 0
      # ota-beta is followed only while it holds a release of the Hub's own major version (a
      # pre-release of another major version is never followed)
      _bv=$(source_version "$OTA_BETA" follow)
      _stv=$(source_version "$OTA_STABLE")
      _own=$(get_local_version)
      if [ -z "$_bv" ] || [ "$(echo "$_bv" | cut -d. -f1)" != "$(echo "${_own#v}" | cut -d. -f1)" ] || \
         { [ -n "$_stv" ] && is_version_newer "$_stv" "$_bv"; }; then
        REPO="$OTA_STABLE"
        PICKED_VER="$_stv"
      else
        PICKED_VER="$_bv"
      fi
      PICKED_REPO="$REPO"
      ;;
  esac
}

# The crossing from v4 to v4-time64 (check and apply on a v4 Hub, stable or beta): the time64
# branch is followed when the v4 branch names a release there (VERSION_TIME64) that is newer than
# what the v4 branch holds, and only from the newest release of the v4 branch: a Hub on an older
# one (also one whose install of that release stopped half way, with the scripts new and hub_util
# old) installs it first, so the crossing always runs with the newest transition code (a fix
# published on the v4 branch reaches every Hub before it crosses). Only a Hub that can take its Linux 6.18 system image (kernel6_fetch:
# the 6.18 kernel and the one data partition): its hub_util accepts that release only with the
# image (ota_verify.c), and update.sh stages its programs until the new root file system boots
# (stage_dir). On beta also the beta branch's pointer, the newer of the two counts.
follow_time64() {
  [ "$ROM_PLATFORM" = v4 ] && [ "$DEV_CHANNEL" != 1 ] || return 0
  [ "$REPO" = "$OTA_STABLE" ] || [ "$REPO" = "$OTA_BETA" ] || return 0
  uname -r | grep -q harmony || return 0
  grep -q '"cache"' /proc/mtd 2>/dev/null && return 0
  _ft_cur="$PICKED_VER"
  [ "$REPO" = "$PICKED_REPO" ] || _ft_cur=""
  [ -n "$_ft_cur" ] || _ft_cur=$(source_version "$REPO")
  [ -n "$_ft_cur" ] || return 0
  is_version_newer "$_ft_cur" "$(get_local_version)" && return 0
  _ft_best=""
  _ft_repo=""
  _ft_srcs="$OTA_STABLE"
  [ "$UPDATE_CHANNEL" = beta ] && _ft_srcs="$OTA_BETA $OTA_STABLE"
  for _ft_src in $_ft_srcs; do
    download_retry "${_ft_src}/VERSION_TIME64?_=${TIMESTAMP}" /tmp/ota_t64.$$ 8 1 || continue
    _ft_v=$(tr -d '\r\n v' < /tmp/ota_t64.$$)
    case "$_ft_v" in ""|*[!0-9.]*) continue ;; esac
    [ -z "$_ft_best" ] || is_version_newer "$_ft_v" "$_ft_best" || continue
    _ft_best="$_ft_v"
    _ft_repo="$OTA_T64_STABLE"
    [ "$_ft_src" = "$OTA_BETA" ] && _ft_repo="$OTA_T64_BETA"
  done
  rm -f /tmp/ota_t64.$$ 2>/dev/null
  [ -n "$_ft_best" ] || return 0
  is_version_newer "$_ft_best" "$_ft_cur" || return 0
  REPO="$_ft_repo"
  PICKED_REPO="$REPO"
  PICKED_VER="$_ft_best"
}

# Writes the text $2 to the file $1 only when it holds something else: the Hub checks by itself
# every day, and each write wears the flash
write_if_changed() {
  [ -f "$1" ] && [ "$(cat "$1" 2>/dev/null)" = "$2" ] && return 0
  printf '%s\n' "$2" > "$1"
}

do_check() {
  LOCAL_VER=$(get_local_version)
  if [ "$DEV_CHANNEL" = 1 ] && ! fetch_usable; then
    echo "{\"ok\":false,\"error\":\"The ${UPDATE_CHANNEL} channel needs the certificate check (hub_fetch, its library and the CA bundle): go back to the stable channel\"}"
    return 1
  fi

  # 1. The source's VERSION file, with retries (read already when the branch was picked)
  REMOTE_VER=""
  [ "$REPO" = "$PICKED_REPO" ] && REMOTE_VER="$PICKED_VER"
  [ -n "$REMOTE_VER" ] || REMOTE_VER=$(source_version "$REPO")

  # 2. Fallback: the GitHub releases API of the same repo (only for a raw.githubusercontent.com
  #    source: another mirror has no releases to ask, and the official ones are not its releases)
  GH_SLUG=""
  case "$REPO" in
    https://raw.githubusercontent.com/*/*)
      GH_SLUG=$(echo "${REPO#https://raw.githubusercontent.com/}" | cut -d/ -f1-2) ;;
  esac
  # (never on a development channel: the project's latest release is not that channel's build)
  if [ -z "$REMOTE_VER" ] && [ -n "$GH_SLUG" ] && [ "$DEV_CHANNEL" != 1 ]; then
    if download_retry "https://api.github.com/repos/${GH_SLUG}/releases/latest" /tmp/gh_rel.$$ 10 2; then
      REMOTE_VER=$(cat /tmp/gh_rel.$$ | awk -F'"tag_name":' '{print $2}' | awk -F'"' '{print $2}' | tr -d '\r\n v')
    fi
  fi

  rm -f /tmp/gh_rel.$$ 2>/dev/null

  if [ -z "$REMOTE_VER" ] && [ "$DEV_CHANNEL" = 1 ]; then
    echo "{\"ok\":false,\"error\":\"No build published for the ${UPDATE_CHANNEL} channel (removed, or not built yet): choose another channel, or ask for a new build\"}"
    return 1
  fi
  if [ -z "$REMOTE_VER" ]; then
    echo "{\"ok\":false,\"error\":\"Could not fetch remote version from ${REPO}\"}"
    return 1
  fi
  # The one-shot marker lets a build older than the installed one through once. The channel's
  # published build is not older (its VERSION was read with the certificate check), so the marker
  # is not needed and goes: kept, a later older build of the channel (an older signed build served
  # again) would still install once.
  if [ "$DEV_CHANNEL" = 1 ] && [ "$DEV_SWITCH" = 1 ] && ! is_version_newer "$LOCAL_VER" "$REMOTE_VER"; then
    rm -f /data/harmony/update_channel_switch 2>/dev/null
    DEV_SWITCH=0
  fi

  # The release's notice (release.json, scripts/publish_ota.py): whether it installs over the
  # air. Optional: an older source has none. It is not signed, so it only words the notice
  # (apply decides on the signed manifest), counts only for the version found, and names no
  # page: the page is always the project's GitHub release.
  INSTALLABLE=1
  RELEASE_URL="https://github.com/Harmony-NG/harmony-ng/releases/tag/v${REMOTE_VER}"
  [ "$DEV_CHANNEL" = 1 ] && RELEASE_URL=$(dev_channel_url)
  if download_retry "${REPO}/v2/release.json?_=${TIMESTAMP}" /tmp/ota_rel.$$ 8 1 || \
     download_retry "${REPO}/release.json?_=${TIMESTAMP}" /tmp/ota_rel.$$ 8 1; then
    if grep -q "\"version\": *\"v*${REMOTE_VER}\"" /tmp/ota_rel.$$ && \
       grep -q '"ota_installable": *false' /tmp/ota_rel.$$; then
      INSTALLABLE=0
    fi
  fi
  rm -f /tmp/ota_rel.$$ 2>/dev/null

  # Another major version (3.x to 4.x: another system) is shown, but installed with the release
  # bundle only. 1.x Hubs with hub_daemon installed are 2.x (healed here).
  LOCAL_MAJOR=$(echo "$LOCAL_VER" | cut -d. -f1)
  REMOTE_MAJOR=$(echo "$REMOTE_VER" | cut -d. -f1)
  if [ -n "$LOCAL_MAJOR" ] && [ -n "$REMOTE_MAJOR" ] && [ "$LOCAL_MAJOR" != "$REMOTE_MAJOR" ]; then
    if [ -x /data/harmony/bin/hub_daemon ] && [ "$LOCAL_MAJOR" = "1" ]; then
      LOCAL_VER="2.0.0"
      LOCAL_MAJOR="2"
      echo "2.0.0" > /data/harmony/VERSION 2>/dev/null || true
    fi
    [ "$LOCAL_MAJOR" != "$REMOTE_MAJOR" ] && INSTALLABLE=0
  fi

  # The next major version (v4, the Linux 6.18 system) has a branch of its own (ota4); the v3
  # branch names it in VERSION_V4 (scripts/publish_ota.py --v4-pointer-branch). It is shown,
  # and installed with the release bundle only.
  # (not on a development channel: its folder has none)
  NEXT_MAJOR=""
  _v4src="$REPO"
  [ "$REPO" = "$OTA_BETA" ] && _v4src="$OTA_STABLE"
  if [ "$DEV_CHANNEL" != 1 ] && download_retry "${_v4src}/VERSION_V4?_=${TIMESTAMP}" /tmp/ota_v4.$$ 8 1; then
    _v4=$(tr -d '\r\n v' < /tmp/ota_v4.$$)
    case "$_v4" in
      ""|*[!0-9.]*) ;;
      *) [ "$(echo "$_v4" | cut -d. -f1)" != "$LOCAL_MAJOR" ] && is_version_newer "$_v4" "$LOCAL_VER" && NEXT_MAJOR="$_v4" ;;
    esac
  fi
  rm -f /tmp/ota_v4.$$ 2>/dev/null

  mkdir -p /data/harmony 2>/dev/null || true
  write_if_changed /data/harmony/latest_version "$REMOTE_VER"

  # newer, back from a development build, or a build chosen right after a channel change
  # (offer_rule; hub_daemon uses the same rule)
  HAS_UPDATE=0
  if [ -n "$(offer_rule "$REMOTE_VER" "$LOCAL_VER")" ]; then
    HAS_UPDATE=1
    [ -f /data/harmony/update_available.flag ] || : > /data/harmony/update_available.flag
  else
    rm -f /data/harmony/update_available.flag 2>/dev/null || true
  fi

  # A development build on stable or beta with nothing offered (ota_no_way_back in
  # payload/source/ota_channel.h, the same text): the way back needs a release not older than the
  # build's base, which the channel does not have yet (while that base is a pre-release, or after
  # a bump before its release). Said instead of "up to date".
  CHECK_MSG=""
  if [ $HAS_UPDATE -eq 0 ] && [ "$(version_fields "$LOCAL_VER")" -ge 4 ] && \
     { [ "$CHANNEL_KIND" = stable ] || [ "$CHANNEL_KIND" = beta ]; }; then
    _lv="${LOCAL_VER#v}"
    _base=$(echo "$_lv" | cut -d. -f1-3)
    if [ "$CHANNEL_KIND" = beta ]; then
      CHECK_MSG="v${_lv} is a development build, and the Beta channel has no release of v${_base} or newer yet: nothing is offered. Install a release with the release bundle (deploy_hub.py), or wait for v${_base}."
    else
      CHECK_MSG="v${_lv} is a development build, and the Stable channel has no release of v${_base} or newer yet: nothing is offered. While v${_base} is a pre-release, choose the Beta channel; otherwise install a release with the release bundle (deploy_hub.py)."
    fi
    echo "[!] $CHECK_MSG" >&2
  fi

  # (no time of the check in it: the file would change with every check; hub_daemon keeps that
  # time in RAM, last_check in GET /api/update-status)
  write_if_changed /data/harmony/update_state.conf "available=${HAS_UPDATE}
local_version=${LOCAL_VER}
remote_version=${REMOTE_VER}
source=${REPO}
channel=${UPDATE_CHANNEL}
ota_installable=${INSTALLABLE}
release_url=${RELEASE_URL}
next_major=${NEXT_MAJOR}"

  echo "{\"ok\":true,\"local_version\":\"${LOCAL_VER}\",\"remote_version\":\"${REMOTE_VER}\",\"update_available\":$([ $HAS_UPDATE -eq 1 ] && echo true || echo false),\"ota_installable\":$([ $INSTALLABLE -eq 1 ] && echo true || echo false),\"release_url\":\"${RELEASE_URL}\",\"next_major_version\":\"${NEXT_MAJOR}\",\"channel\":\"${UPDATE_CHANNEL}\"$([ -n "$CHECK_MSG" ] && printf ',"message":"%s"' "$CHECK_MSG")}"
  return 0
}

# The services restart at the end of an update must not cut an activity switch in the middle (the devices
# were left half switched). hub_daemon refuses to start an update while one runs, but a switch can
# start during the download: wait until GET /api/activity (loopback, no login) reports no switch,
# no queued request and no steps left to send, twice 1 s apart (a finished switch hands over to its
# queued follower in between). Gives up after UPDATE_ACTIVITY_WAIT_SECS (600 s) and restarts anyway
# (the new files are installed already). A query that fails is "unknown", not "no switch": only a
# hub_daemon that is not running means no switch; one that does not answer for
# UPDATE_ACTIVITY_FAIL_SECS (60 s) in a row lets the restart go on. Times are real seconds from
# /proc/uptime (a query can take 3 s; no steps when SNTP sets the clock), counted from the sleeps
# when it cannot be read.
UPTIME_FILE="${UPDATE_UPTIME_FILE:-/proc/uptime}"
now_secs() {
  _up=""
  read -r _up _rest 2>/dev/null < "$UPTIME_FILE"
  _up="${_up%%.*}"
  case "$_up" in ''|*[!0-9]*) echo "" ;; *) echo "$_up" ;; esac
}
# seconds since $1 (now_secs), or $2 (counted from the sleeps) when the uptime cannot be read
since_secs() {
  _n=$(now_secs)
  if [ -n "$1" ] && [ -n "$_n" ]; then echo $((_n - $1)); else echo "$2"; fi
}
wait_activity_switch() {
  local max="${UPDATE_ACTIVITY_WAIT_SECS:-600}"
  local fail_max="${UPDATE_ACTIVITY_FAIL_SECS:-60}"
  case "$max" in ''|*[!0-9]*) max=600 ;; esac
  case "$fail_max" in ''|*[!0-9]*) fail_max=60 ;; esac
  local start
  start=$(now_secs)
  local counted=0
  local fail_start=""
  local fail_counted=0
  local idle=0
  local said=0
  local st
  local qstart
  led_keep
  while [ "$(since_secs "$start" "$counted")" -lt "$max" ]; do
    # a fresh busy file is enough here: hub_daemon then leaves the light alone
    [ -n "$LED_UPDATING" ] && touch "$HUB_LED_BUSY" 2>/dev/null
    qstart=$(now_secs)
    if st=$($WGET -q -T 3 -O - "http://127.0.0.1:8089/api/activity" 2>/dev/null); then
      fail_start=""
      fail_counted=0
      if ! echo "$st" | grep -q '"busy":[[:space:]]*true' && \
         ! echo "$st" | grep -q '"sending":[[:space:]]*true' && \
         ! echo "$st" | grep -q '"queued":[[:space:]]*"'; then
        idle=$((idle + 1))
        if [ "$idle" -ge 2 ]; then
          [ "$said" = 1 ] && echo "[+] Activity switch finished after $(since_secs "$start" "$counted") s."
          return 0
        fi
        sleep 1
        counted=$((counted + 1))
        continue
      fi
      idle=0
      if [ "$said" = 0 ]; then
        echo "[*] An activity switch is running: the restart waits until it has finished (at most ${max} s)."
        said=1
      fi
    else
      idle=0
      if ! pidof hub_daemon >/dev/null 2>&1; then
        return 0
      fi
      if [ -z "$fail_start" ]; then
        fail_start="$qstart" # from the start of the first failed query
        [ -z "$fail_start" ] && fail_start="none"
      fi
      _fs="$fail_start"
      [ "$_fs" = "none" ] && _fs=""
      fail_counted=$((fail_counted + 2))
      if [ "$(since_secs "$_fs" "$fail_counted")" -ge "$fail_max" ]; then
        echo "[!] hub_daemon has not answered for $(since_secs "$_fs" "$fail_counted") s: restarting anyway."
        return 0
      fi
    fi
    sleep 2
    counted=$((counted + 2))
  done
  if [ "$idle" -gt 0 ]; then
    echo "[*] Waited $(since_secs "$start" "$counted") s: restarting."
  else
    echo "[!] The activity switch is still running after $(since_secs "$start" "$counted") s: restarting anyway."
  fi
  return 0
}

# What the Linux 6.18 system no longer uses (update.sh cleanup; also run by build/deploy_hub.py
# and after an update): the stock-era static tools and test leftovers, the fallback boot's old
# modules, a refused root file system image, and the unionfs whiteout files (.wh.*) the stock
# kernel left in the data partition (overlayfs ignores them). What Harmony-NG uses stays: the
# rescue scripts in /cache/kernel6, the links in /cache/bin, the stock resources (the stock
# configuration import reads them) and /data/stock_backup.
cleanup_stale() {
  uname -r | grep -q harmony || return 0
  # the fallback boot (no overlay root) loads its drivers from /cache/kernel6/modules
  grep -q '^overlay / overlay' /proc/mounts && rm -rf /cache/kernel6/modules 2>/dev/null
  rm -rf /cache/kernel6/rootfs.sqfs.failed /cache/kernel6/rootfs.sqfs.new /cache/busybox /cache/codex_* \
         /data/codex /data/codex_p /data/codex_rf /data/hub_rf /data/dropbearmulti \
         /data/test_hub_tx /data/rf_pair_test /data/remote_ui.ota.gz 2>/dev/null
  # copies of stock programs that releases up to 3.x made non-executable (chmod -x on the stock union
  # root) came along with the data partition; the 6.18 root file system (/rom) has none of these paths
  if grep -q '^overlay / overlay' /proc/mounts && [ -d /rom/usr ]; then
    for _p in /usr/bin/hal /usr/sbin/bluetoothd /usr/bin/dbus-daemon /usr/bin/watchdog /opt/luaworks/luaworks; do
      [ -e "/rom$_p" ] || rm -f "$_p" 2>/dev/null
    done
    [ -e /rom/opt/luaworks ] || rmdir /opt/luaworks 2>/dev/null
    [ -e /rom/opt ] || rmdir /opt 2>/dev/null
  fi
  # through the overlay root (not its upper directory, which may not change while mounted)
  grep -q '^overlay / overlay' /proc/mounts && find / -xdev -name '.wh.*' -exec rm -rf {} + 2>/dev/null
  return 0
}

# A release with the Linux 6.18 system image (kernel6/ in the manifest, scripts/publish_ota.py),
# on a Hub that runs it, in two steps. kernel6_fetch runs before anything is installed: download,
# signature check, room in /cache, and the root file system copied to
# /cache/kernel6/rootfs.sqfs.new. Any failure there stops the update with nothing changed, so it
# can run again (the version is not recorded). The copy leaves the RAM with only the kernel image
# (at most 1.875 MB) while the package installs; apply_locked removes rootfs.sqfs.new when the
# update fails, rc.sh at the next boot after a power cut. apply_kernel6, after the install,
# stages the root file system (/cache/kernel6/rootfs.sqfs: the kernel's init writes it at the
# next boot, before it mounts it, build/kernel6/init.c), then writes the kernel. Staged first: a failure leaves the old kernel
# with the old root file system.
# kernel6_fetch: 0 with K6=1 when the image is ready, 0 with K6=0 when there is none to write (no
# 6.18 system, no image in the release, the old flash layout), 1 when the update must stop.
K6=0
# A system on a USB stick (U-Boot-NG, harmony.usb=<name>, docs/USB_BOOT.md): K6_USB=1, its folder
# K6_STICK on the stick (/usb, K6_USB_MNT in tests), and the kernel is the USB one
K6_USB=0
K6_STICK=""
K6_KERNEL=harmony-hub-flash.uImage
# where the root file system image waits for apply_kernel6: on a stick already in the system's
# folder (/cache is a bind mount of it: a rename from there would be a second copy)
K6_ROOT_NEW=/cache/kernel6/rootfs.sqfs.new

# the folder of the running stick system, empty on a flash boot
k6_stick_dir() {
  _sys=$(tr ' ' '\n' < /proc/cmdline 2>/dev/null | sed -n '/^harmony\.usb=/{s/^harmony\.usb=//p;q}')
  case "$_sys" in "" | .* | */* | *[!A-Za-z0-9._-]*) return 0 ;; esac
  echo "${K6_USB_MNT:-/usb}/harmony/$_sys"
}

# the image copies of an update that ended before apply_kernel6 used them
k6_tmp_drop() {
  rm -f /cache/kernel6/rootfs.sqfs.new 2>/dev/null
  _kd=$(k6_stick_dir)
  [ -n "$_kd" ] && rm -f "$_kd/rootfs.sqfs.tmp" "$_kd/uImage.tmp" 2>/dev/null
  return 0
}

# A root file system an earlier update left in $1 (a stick system's folder) for the next boot,
# settled now as usb_root.sh does then: in place under the kernel of its tag, else dropped. Then
# uImage and rootfs.sqfs are a pair, and an update that fails after this leaves that pair (the
# running system keeps the file it has mounted).
k6_stick_settle() {
  if [ -f "$1/rootfs.sqfs.new" ]; then
    _kt=$(head -c 8 "$1/rootfs.sqfs.new.kernel" 2>/dev/null)
    if [ ! -f "$1/rootfs.sqfs.new.kernel" ] ||
       { [ ${#_kt} = 8 ] && [ "$_kt" = "$($BB od -An -tx1 -j24 -N4 "$1/uImage" | tr -d ' \n')" ]; }; then
      mv -f "$1/rootfs.sqfs.new" "$1/rootfs.sqfs" || return 1
    else
      rm -f "$1/rootfs.sqfs.new"
    fi
    sync
  fi
  rm -f "$1/rootfs.sqfs.new.kernel"
  return 0
}

kernel6_fetch() {
  K6=0
  K6_USB=0
  K6_STICK=""
  K6_KERNEL=harmony-hub-flash.uImage
  K6_ROOT_NEW=/cache/kernel6/rootfs.sqfs.new
  K6_DEFER_KB=0
  KPKG_KB=0
  KPKG_NEW=""
  KPKG_STORED=""
  # a copy left by an update that was cut (power, kill -9: no EXIT trap) would count against the
  # room below
  k6_tmp_drop
  uname -r | grep -q harmony || return 0
  grep -q '"kernel6/harmony-hub-flash.uImage"' "$TMPDIR/manifest.json" 2>/dev/null || return 0
  grep -q '"kernel6/harmony-hub-rootfs.sqfs"' "$TMPDIR/manifest.json" 2>/dev/null || return 0
  # Booted from a USB stick (U-Boot-NG, harmony.usb=<name>, docs/USB_BOOT.md): the flash is
  # read-only, and the stick system runs the USB kernel (harmony-hub-usb.uImage). The update puts
  # that kernel and the root file system in the system's folder on the stick (apply_kernel6,
  # kernel6_stick). A release without the USB kernel (from before it was published) updates only
  # the programs when it has the kernel build the stick runs, and stops for another build.
  if grep -q '\(^\| \)harmony\.usb=' /proc/cmdline 2>/dev/null; then
    _sys=$(tr ' ' '\n' < /proc/cmdline | sed -n '/^harmony\.usb=/{s/^harmony\.usb=//p;q}')
    case "$_sys" in
      "" | .* | */* | *[!A-Za-z0-9._-]*)
        echo "[-] This Hub runs a system from a USB stick with a bad name ('$_sys'). Nothing was changed."
        return 1 ;;
    esac
    if ! grep -q '"kernel6/harmony-hub-usb.uImage"' "$TMPDIR/manifest.json" 2>/dev/null; then
      if kpkg_release_has_build "$KPKG_BUILD"; then
        echo "[*] This Hub runs a system from a USB stick, and the release has its Linux 6.18 build but no USB kernel: only the programs are updated."
        return 0
      fi
      echo "[-] This Hub runs a system from a USB stick, and the release has another Linux 6.18 build but no USB kernel for it. Nothing was changed."
      echo "    Update the stick system from a PC (python tools/install_usb_boot.py --update), or on the Hub with /usr/lib/kernel6/usb_boot.sh update."
      return 1
    fi
    K6_STICK="${K6_USB_MNT:-/usb}/harmony/$_sys"
    if [ ! -f "$K6_STICK/uImage" ]; then
      echo "[-] The folder of this USB stick system ($K6_STICK) was not found. Nothing was changed."
      return 1
    fi
    K6_USB=1
    K6_KERNEL=harmony-hub-usb.uImage
    K6_ROOT_NEW="$K6_STICK/rootfs.sqfs.tmp"
    if ! k6_stick_settle "$K6_STICK"; then
      echo "[-] The last update could not be finished on the USB stick. Restart the Hub, then run the update again."
      return 1
    fi
  fi
  # The switch to the one data partition (stock data + cache, build/kernel6/init.c) is done by
  # the install tool only (tools/install_kernel6.py), never by an update
  if [ "$K6_USB" = 0 ] && grep -q '"cache"' /proc/mtd; then
    echo "[-] This Hub still has the old flash layout (separate cache partition): the system image is not updated."
    echo "    Run the install tool from a PC: python tools/install_kernel6.py <hub-ip>"
    return 0
  fi
  echo "[*] Linux 6.18 system image in the release: kernel and root file system${K6_STICK:+ (for the USB stick)}..."
  for _f in "$K6_KERNEL" harmony-hub-rootfs.sqfs; do
    if ! download_retry "${REPO}/kernel6/${_f}?_=${TIMESTAMP}" "$TMPDIR/$_f" 35 3 signed; then
      k6_tmp_drop
      echo "[-] kernel6/$_f could not be downloaded. Nothing was changed: run the update again."
      return 1
    fi
    if ! verify_files "kernel6/$_f=$TMPDIR/$_f"; then
      k6_tmp_drop
      echo "[-] kernel6/$_f does not match the signed manifest. Nothing was changed."
      return 1
    fi
    # the USB kernel to the stick at once: its RAM is free before the root file system comes
    if [ "$K6_USB" = 1 ] && [ "$_f" = "$K6_KERNEL" ]; then
      if ! cp "$TMPDIR/$_f" "$K6_STICK/uImage.tmp"; then
        k6_tmp_drop
        echo "[-] The kernel could not be copied to the USB stick (full?). Nothing was changed: free space and run the update again."
        return 1
      fi
      rm -f "$TMPDIR/$_f"
    fi
  done
  # the kernel module packages this Hub cannot do without, of the new system's kernel build: their
  # room counts here, and they are stored on flash beside the running system's once the image is
  K6_PF=$(kpkg_platform)
  kpkg_prune
  kpkg_plan required
  # a root file system boot does not need the fallback boot's modules any more
  grep -q '^overlay / overlay' /proc/mounts && rm -rf /cache/kernel6/modules 2>/dev/null
  _need=$(( $(wc -c < "$TMPDIR/harmony-hub-rootfs.sqfs") / 1024 + 64 + $(flash_reserve_kb) + KPKG_KB ))
  # on a stick (/cache is its system's cache/): 1 MB to spare. The kernel is there already, and the
  # root file system is copied once, then renamed.
  [ "$K6_USB" = 1 ] && _need=$((_need + 1024))
  mkdir -p /cache/kernel6
  # /cache/kernel6 is on flash also when /cache is on a USB stick (usb_storage.sh); -P: one line
  # per file system also with a long device name (install_room_check)
  _free=$(flash_free_kb /cache/kernel6)
  # Fits only without the icon archive (on the same flash, not on a USB stick): nothing removed
  # here, as the package's needs are not known yet. The image stays in RAM (K6_DEFER_KB), and
  # install_room_check decides with both, before kernel6_store copies it.
  _di=$(icons_dest)
  if [ "${_free:-0}" -lt "$_need" ] && [ -f "$_di" ] && [ ! -L "$_di" ] &&
     [ "$(df -Pk "$_di" 2>/dev/null | awk 'NR == 2 { print $1 }')" = \
       "$(df -Pk /cache/kernel6 2>/dev/null | awk 'NR == 2 { print $1 }')" ] &&
     flash_bytes "$_di" && [ $(( ${_free:-0} + _fb_bytes / 1024 )) -ge "$_need" ]; then
    K6_DEFER_KB=$((_need - $(flash_reserve_kb) - KPKG_KB))
    K6=1
    echo "[*] The root file system fits only if the icon archive goes: decided with the package's room check."
    return 0
  fi
  if [ "${_free:-0}" -lt "$_need" ]; then
    echo "[-] /cache has ${_free} KB free, the root file system${KPKG_NEW:+ and its kernel module packages (${KPKG_NEW# })} need ${_need} KB. Nothing was changed: free space and run the update again.$(kpkg_hint)"
    k6_tmp_drop
    return 1
  fi
  if ! cp "$TMPDIR/harmony-hub-rootfs.sqfs" "$K6_ROOT_NEW"; then
    k6_tmp_drop
    echo "[-] The root file system could not be stored in /cache. Nothing was changed: free space and run the update again."
    return 1
  fi
  rm -f "$TMPDIR/harmony-hub-rootfs.sqfs"
  if ! kpkg_get "$K6_PF"; then
    k6_tmp_drop
    kpkg_get_failed
    return 1
  fi
  K6=1
  return 0
}

# kernel6_store: the root file system image kernel6_fetch left in RAM (K6_DEFER_KB), copied to
# /cache/kernel6/rootfs.sqfs.new once install_room_check passed, before anything is installed, and
# the packages that go with it
K6_DEFER_KB=0
K6_PF=v4
kernel6_store() {
  [ "${K6_DEFER_KB:-0}" -gt 0 ] || return 0
  if ! cp "$TMPDIR/harmony-hub-rootfs.sqfs" "$K6_ROOT_NEW"; then
    k6_tmp_drop
    echo "[-] The root file system could not be stored in /cache. Nothing was changed: free space and run the update again."
    return 1
  fi
  rm -f "$TMPDIR/harmony-hub-rootfs.sqfs"
  K6_DEFER_KB=0
  if ! kpkg_get "$K6_PF"; then
    k6_tmp_drop
    kpkg_get_failed
    return 1
  fi
  return 0
}

# Platform guard: never leave Hub binaries of another platform on the running root file system.
# "v4-time64" (uClibc-ng 1.0.59) has 64-bit time_t, an ABI break against "v4" (1.0.24): a program
# of one on the other's libc.so.0 reads garbage times and oversized structs. NEW_PLATFORM: the
# signed manifest's "platform" (none: v4), against ROM_PLATFORM. Another one only with the
# matching Linux 6.18 system image (K6=1, kernel6_fetch): the crossing, whose programs are staged
# (STAGE) and put in place by the new root file system at its first boot. hub_util ota-verify
# already refuses another platform than its own build's, except that crossing (ota_verify.c).
platform_guard() {
  NEW_PLATFORM=$(sed -n 's/.*"platform"[: ]*"\([^"]*\)".*/\1/p' "$TMPDIR/manifest.json" | awk 'NR == 1')
  [ -n "$NEW_PLATFORM" ] || NEW_PLATFORM="v4"
  STAGE=""
  if [ "$NEW_PLATFORM" = "$ROM_PLATFORM" ]; then
    # A crossing pending (its root file system and stage, the Hub not restarted): an update of the
    # running platform must replace that root with its own, or the next boot puts the crossing's
    # programs over this update's
    if [ "$K6" != 1 ] && [ -f /cache/kernel6/rootfs.sqfs ] && [ -d "$STAGE_DIR" ] &&
       [ "$(cat "$STAGE_DIR/platform" 2>/dev/null)" != "$ROM_PLATFORM" ]; then
      echo "[-] A crossing to another platform is pending (the Hub was not restarted after it), and this update carries no Linux 6.18 system image to replace it. Restart the Hub first, then run the update again. Nothing was changed."
      return 1
    fi
    return 0
  fi
  if [ "$K6" != 1 ]; then
    echo "[-] This update is for platform ${NEW_PLATFORM} but the Hub runs ${ROM_PLATFORM}, and the update carries no Linux 6.18 system image to switch the root file system. Installing it would leave the Hub with programs its C library cannot run. Aborting update, nothing was changed."
    return 1
  fi
  # Built beside the stage of a crossing that is still pending (its root file system staged, the
  # Hub not restarted yet): that one stays with its root until stage_commit swaps both. The
  # version the old programs are, and their development build mark: rc.sh puts them back when the
  # new root file system does not boot (the staged programs then never run). When a crossing is
  # pending, VERSION already names it and its install removed or replaced installed_build: the
  # programs that run are still those its stage recorded, so that record is carried over.
  _pg_prev="$LOCAL_VER"
  _pg_build=/data/harmony/installed_build
  if [ -f /cache/kernel6/rootfs.sqfs ] && [ -f "$STAGE_DIR/prev_version" ] && [ ! -e "$STAGE_DIR/superseded" ]; then
    _pg_prev=$(cat "$STAGE_DIR/prev_version" 2>/dev/null)
    _pg_build="$STAGE_DIR/prev_installed_build"
  fi
  rm -rf "$STAGE_DIR.new" 2>/dev/null
  if [ -z "$_pg_prev" ] || ! mkdir -p "$STAGE_DIR.new/bin" "$STAGE_DIR.new/lib" ||
     ! { echo "$_pg_prev" > "$STAGE_DIR.new/prev_version"; } 2>/dev/null ||
     { [ -f "$_pg_build" ] && ! cp "$_pg_build" "$STAGE_DIR.new/prev_installed_build" 2>/dev/null; }; then
    rm -rf "$STAGE_DIR.new" 2>/dev/null
    echo "[-] $STAGE_DIR could not be created. Nothing was changed: free space and run the update again."
    return 1
  fi
  STAGE="$STAGE_DIR.new"
  echo "[*] Crossing from platform ${ROM_PLATFORM} to ${NEW_PLATFORM}: the new programs are staged in $STAGE_DIR and take their place at the first boot of the new root file system."
  return 0
}

# apply_kernel6: the programs staged for a crossing take the place of a pending root's stage,
# BEFORE the new root file system moves (a cut between the two renames then leaves either the old
# root with the new stage, which the old root's rc.sh drops, or the new root with its stage; never
# a v4-time64 root without its programs). For an update of the running platform it runs after the
# root moved: a stage left by a pending crossing goes with that root. 1 when the stage could not be
# put in place. A pending crossing's stage is set aside as stage.old, not removed, until the new
# one is in place: a cut between leaves the pending root its stage (apply_locked, or rc.sh at the
# next boot, puts stage.old back when there is no stage).
stage_commit() {
  if [ -z "$STAGE" ]; then
    rm -rf "$STAGE_DIR" "$STAGE_DIR.old" 2>/dev/null
    return 0
  fi
  rm -rf "$STAGE_DIR.old" 2>/dev/null
  if [ -d "$STAGE_DIR" ] && ! mv -f "$STAGE_DIR" "$STAGE_DIR.old" 2>/dev/null; then
    return 1
  fi
  if ! mv -f "$STAGE" "$STAGE_DIR" 2>/dev/null; then
    [ -d "$STAGE_DIR.old" ] && mv -f "$STAGE_DIR.old" "$STAGE_DIR" 2>/dev/null
    return 1
  fi
  rm -rf "$STAGE_DIR.old" 2>/dev/null
  STAGE="$STAGE_DIR"
  return 0
}

# A stage set aside by a stage_commit that was cut (stage.old, no stage): it is the pending root's
stage_recover() {
  if [ -d "$STAGE_DIR.old" ]; then
    if [ -d "$STAGE_DIR" ]; then
      rm -rf "$STAGE_DIR.old" 2>/dev/null
    else
      mv -f "$STAGE_DIR.old" "$STAGE_DIR" 2>/dev/null
    fi
  fi
}

# stage_supersede: an update of the running platform over a pending crossing, right before it
# installs its programs in place: that crossing's record no longer names the programs in place, so
# neither stage_drop, platform_guard nor rc.sh uses it when the stage is dropped or replaced.
stage_supersede() {
  if [ -z "$STAGE" ] && [ -d "$STAGE_DIR" ]; then
    { echo > "$STAGE_DIR/superseded"; } 2>/dev/null
  fi
  return 0
}

# stage_drop: removes every stage (stage, stage.new, stage.old). A crossing's stage records the
# version of the programs that run and their development build mark (platform_guard): a failed
# update that drops a pending crossing with it (its root file system goes too) leaves those
# programs, so their record is put back first, as rc.sh does for a refused root file system.
# From stage.old or stage (a committed stage carries the pending one's record). Not from
# stage.new alone: no install of this apply wrote the versions yet. Not from a stage an update of
# the running platform superseded (the programs in place are then that update's).
stage_drop() {
  for _sd in "$STAGE_DIR.old" "$STAGE_DIR"; do
    [ -f "$_sd/prev_version" ] && [ ! -e "$_sd/superseded" ] || continue
    _sv=$(cat "$_sd/prev_version" 2>/dev/null)
    [ -n "$_sv" ] || continue
    for _sf in VERSION remote_ui.version; do
      { echo "$_sv" > /data/harmony/$_sf.new && mv -f /data/harmony/$_sf.new /data/harmony/$_sf; } 2>/dev/null
    done
    [ -f /etc/harmony_version ] && { echo "$_sv" > /etc/harmony_version; } 2>/dev/null
    if [ -f "$_sd/prev_installed_build" ]; then
      cp "$_sd/prev_installed_build" /data/harmony/installed_build.new 2>/dev/null &&
        mv -f /data/harmony/installed_build.new /data/harmony/installed_build
    else
      rm -f /data/harmony/installed_build 2>/dev/null
    fi
    break
  done
  rm -rf "$STAGE_DIR" "$STAGE_DIR.new" "$STAGE_DIR.old" 2>/dev/null
}

# The rule a crossing relies on: install_bundle installs the scripts (init.sh, update.sh,
# network_manager.sh, safe_reboot.sh, rcS.local), the CA bundle, the web UI and the icons in place
# also for a crossing, and only the programs and libraries are staged. A crossing that fails (the
# kernel write, a refused root file system) leaves these new files with the old programs. So every
# release's scripts and web UI must work with the programs of every release a Hub can be left on
# by a failed crossing (the transition release on: platform v4), for as long as Hubs can fail to
# cross. Never move a program's work into a script, or a script's into a program, without that.

# The marks are written with echo in a group: a redirection that fails on a special builtin
# (": > file") ends the shell, and the caller's clean-up (services restart) would not run.

# The kernel partition holds no bootable kernel (the header block is erased first): one "[-]"
# line (the first one is the update's error in the web UI) and the mark
# /tmp/harmony_kernel_incomplete (no reboot route). 2 fails the update.
kernel6_incomplete() {
  echo "[-] The kernel could not be written and the kernel partition is incomplete: do not restart the Hub. Run the update again, or the install tool from a PC (tools/install_kernel6.py)."
  { echo > /tmp/harmony_kernel_incomplete; } 2>/dev/null || echo "[!] The mark /tmp/harmony_kernel_incomplete could not be written."
  return 2
}

# The kernel was not written in this run: $1 is the line to show. A kernel partition an earlier
# apply left incomplete is still incomplete (2). Otherwise the old system stays whole (3) and the
# mark /data/harmony/kernel_retry, on flash so that a restart keeps it, holds the version whose
# kernel step did not run: that version may run again (rewritten only when it differs).
kernel6_not_written() {
  [ "$K6_WAS_INCOMPLETE" = 1 ] && { kernel6_incomplete; return 2; }
  echo "$1"
  [ "$(cat /data/harmony/kernel_retry 2>/dev/null)" = "$NEW_VER" ] ||
    { echo "$NEW_VER" > /data/harmony/kernel_retry; } 2>/dev/null ||
    echo "[!] The mark /data/harmony/kernel_retry could not be written: after a restart the update is not offered again."
  return 3
}

# kernel_retry_early: an update with a system image (K6=1) marks its version for a retry where its
# programs start to move (both install paths, and apply_kernel6 again): a kill, power cut or failed
# install from there to the written kernel leaves the version offered again, also once the new
# hub_daemon has recorded it. Not over a kernel partition an earlier run left incomplete:
# /tmp/harmony_kernel_incomplete already offers it (kernel6_not_written). A mark naming a version
# that never ran is dropped by the next apply of another version and not offered by ota_kernel_retry.
kernel_retry_early() {
  [ "$K6" = 1 ] || return 0
  [ -e /tmp/harmony_kernel_incomplete ] && return 0
  [ "$(cat /data/harmony/kernel_retry 2>/dev/null)" = "$NEW_VER" ] ||
    { echo "$NEW_VER" > /data/harmony/kernel_retry; } 2>/dev/null
  return 0
}

# apply_kernel6: 0 when the system was updated and needs a reboot, 1 when there was nothing to
# write (K6=0), 2 when the kernel partition is incomplete (kernel6_incomplete), 3 when the kernel
# was not written and the old system stays whole (the root file system not staged, or both tries
# of flash-image ended before anything was erased: its exit code 3; kernel6_not_written). With 2
# and 3 the update fails; the restarted (new) hub_daemon records the new version, and either mark
# lets the same version be applied again and keeps the update offered. A written kernel removes
# both.
# one try of the kernel write, in the background with its pid in /tmp/harmony_kernel_step: if
# this shell is killed meanwhile, apply_locked waits for the orphaned writer (kernel6_killed)
kernel6_flash() {
  [ -n "$LED_UPDATING" ] && led_keep
  # kernel + kernel2 (stock U-Boot layout), or one kernel partition (U-Boot-NG layout)
  "$HUB_UTIL" flash-image "$TMPDIR/harmony-hub-flash.uImage" "/dev/$_k" ${_k2:+"/dev/$_k2"} &
  _fp=$!
  { echo "$_fp" > /tmp/harmony_kernel_step; } 2>/dev/null
  wait "$_fp"
}

# kernel6_stick: apply_kernel6 on a system booted from a USB stick (K6_USB=1). Nothing is written
# to the flash: the USB kernel and the root file system go to the system's folder on the stick
# (K6_STICK), copied beside the running ones first (kernel6_fetch: rootfs.sqfs.tmp and uImage.tmp). Then, in this order: the root's kernel tag
# (rootfs.sqfs.new.kernel), the root as rootfs.sqfs.new, the kernel as uImage. usb_root.sh puts
# rootfs.sqfs.new in place at the next boot only under the kernel of its tag: a cut between the
# two renames boots the old kernel with the old root. Same exit codes as apply_kernel6.
kernel6_stick() {
  _s=$K6_STICK
  [ -n "$LED_UPDATING" ] && led_keep
  sync
  # a copy gone since kernel6_fetch (usb_boot.sh update meanwhile): no tag, and what is in the
  # folder now stays as it is
  if [ ! -f "$_s/uImage.tmp" ] || [ ! -f "$_s/rootfs.sqfs.tmp" ]; then
    stage_drop
    kernel6_not_written "[-] The new system's copies on the USB stick are gone (changed by another tool meanwhile): nothing was put in place, the system on the stick stays as it is. Run the update again."
    return $?
  fi
  if ! { $BB od -An -tx1 -j24 -N4 "$_s/uImage.tmp" | tr -d ' \n'; echo; } > "$_s/rootfs.sqfs.new.kernel" || ! sync ||
     ! mv -f "$_s/rootfs.sqfs.tmp" "$_s/rootfs.sqfs.new" || ! sync || ! mv -f "$_s/uImage.tmp" "$_s/uImage"; then
    rm -f "$_s/rootfs.sqfs.tmp" "$_s/uImage.tmp" "$_s/rootfs.sqfs.new" "$_s/rootfs.sqfs.new.kernel"
    sync
    stage_drop
    kernel6_not_written "[-] The new system could not be put in place on the USB stick: the old system stays (the Hub can be restarted). Run the update again."
    return $?
  fi
  sync
  # the running platform: a pending crossing's stage goes with the root this one replaced
  [ -n "$STAGE" ] || stage_commit
  rm -f /data/harmony/kernel_retry
  echo "[+] The new Linux 6.18 system is on the USB stick: kernel and root file system in place at the next boot."
  return 0
}

# apply_locked, after the apply subshell died inside the kernel step (kill -9, an OOM kill; TERM):
# the kernel partition may be half written. Wait for a flash-image still running (at most 5
# minutes; the lock stays meanwhile, so no second writer starts), keep the incomplete mark (set
# before the first try), drop the staged root file system (never a new root under an unknown
# kernel), and start the services the kernel step stopped.
kernel6_killed() {
  _fp=$(cat /tmp/harmony_kernel_step 2>/dev/null)
  _n=0
  while [ -n "$_fp" ] && [ $_n -lt 300 ] && kill -0 "$_fp" 2>/dev/null; do
    sleep 1
    _n=$((_n + 1))
  done
  { echo > /tmp/harmony_kernel_incomplete; } 2>/dev/null
  rm -f /tmp/harmony_kernel_step /cache/kernel6/rootfs.sqfs /cache/kernel6/rootfs.sqfs.kernel 2>/dev/null
  stage_drop
  echo "[-] The update was stopped during the kernel write: the kernel partition may be incomplete. Do not restart the Hub; run the update again, or the install tool from a PC (tools/install_kernel6.py)."
  rm -f /tmp/harmony_stop "$HUB_LED_BUSY" 2>/dev/null || true
  restart_services
  return 0
}

apply_kernel6() {
  [ "$K6" = 1 ] || return 1
  # an earlier run left the kernel partition incomplete (before this run sets the mark itself)
  K6_WAS_INCOMPLETE=0
  [ -e /tmp/harmony_kernel_incomplete ] && K6_WAS_INCOMPLETE=1
  # The retry mark of this version (already written where the programs started to move): a kill
  # or power cut from here to the written kernel leaves this update's programs (in place, or
  # staged on a pending root) without its kernel and root file system, and the next check offers
  # this version again (a written kernel or the version record removes the mark)
  kernel_retry_early
  # the packages nothing uses now: when they fit beside all the rest (the required ones are on
  # flash since kernel6_fetch). Before the root file system is staged, so that little time passes
  # between that and the written kernel.
  kpkg_bring_optional "$K6_PF"
  # hub_rf and hub_btstack stop below: not in the middle of an activity switch. Waited for here,
  # so that no root file system stands staged beside the old kernel meanwhile.
  wait_activity_switch
  # a crossing: its stage first, then its root (stage_commit above)
  if [ -n "$STAGE" ] && ! stage_commit; then
    k6_tmp_drop
    rm -f /cache/kernel6/rootfs.sqfs /cache/kernel6/rootfs.sqfs.kernel
    stage_drop
    kernel6_not_written "[-] The staged programs could not be put beside the root file system in /cache: the kernel was not written and the old system stays (the Hub can be restarted). Run the update again."
    return $?
  fi
  if [ "$K6_USB" = 1 ]; then
    kernel6_stick
    return $?
  fi
  # the kernel this root goes with: the data CRC of its uImage header (build/kernel6/init.c drops
  # a staged root whose kernel is not in flash, as after a cut update repaired with another release)
  { $BB od -An -tx1 -j24 -N4 "$TMPDIR/harmony-hub-flash.uImage" | tr -d ' \n'; echo; } \
    > /cache/kernel6/rootfs.sqfs.kernel 2>/dev/null || rm -f /cache/kernel6/rootfs.sqfs.kernel
  if ! mv -f /cache/kernel6/rootfs.sqfs.new /cache/kernel6/rootfs.sqfs; then
    rm -f /cache/kernel6/rootfs.sqfs.new /cache/kernel6/rootfs.sqfs /cache/kernel6/rootfs.sqfs.kernel
    stage_drop
    kernel6_not_written "[-] The root file system could not be staged in /cache: the kernel was not written and the old system stays (the Hub can be restarted). Run the update again."
    return $?
  fi
  # the running platform: a pending crossing's stage goes with the root this one replaced
  if [ -z "$STAGE" ]; then
    stage_commit
  fi
  kpkg_mark_synced
  # the CC2544 shares the SPI bus with the flash (hub_util refuses while hub_rf runs); the stop
  # flag keeps init.sh's supervisor from starting them again during the write and its retry
  touch /tmp/harmony_stop
  killall -9 hub_rf hub_btstack 2>/dev/null
  sleep 1
  _k=$(grep '"kernel"' /proc/mtd | cut -d: -f1)
  _k2=$(grep '"kernel2"' /proc/mtd | cut -d: -f1)
  # From here the kernel partition may change: the incomplete mark first, so that it stays if
  # this shell is killed during the write (kernel6_killed). It goes when the kernel is written,
  # or when both tries wrote nothing and no earlier run had left it.
  { echo > /tmp/harmony_kernel_incomplete; } 2>/dev/null
  # flash-image exit code 3: refused or failed before anything was erased or written (the old
  # kernel is whole); any other failure may have erased the header block
  kernel6_flash
  _rc1=$?
  if [ $_rc1 != 0 ]; then
    # blocks that already match are skipped: a second try is cheap and may finish the write
    echo "[!] The kernel write failed: trying once more..."
    killall -9 hub_rf hub_btstack 2>/dev/null
    sleep 2
    kernel6_flash
    _rc2=$?
    if [ $_rc2 != 0 ]; then
      # never a new root under an old kernel
      rm -f /cache/kernel6/rootfs.sqfs /cache/kernel6/rootfs.sqfs.kernel /tmp/harmony_kernel_step
      if [ $_rc1 = 3 ] && [ $_rc2 = 3 ]; then
        [ "$K6_WAS_INCOMPLETE" = 1 ] || rm -f /tmp/harmony_kernel_incomplete
        kernel6_not_written "[-] The kernel was not written (nothing was erased) and the old system stays (the Hub can be restarted). Run the update again."
        return $?
      fi
      # the header block was erased: the restarted (new) hub_daemon records the new version, the
      # mark lets the same version be applied again, keeps the update offered and blocks reboots
      kernel6_incomplete
      return 2
    fi
  fi
  rm -f /tmp/harmony_kernel_incomplete /data/harmony/kernel_retry /tmp/harmony_kernel_step
  echo "[+] Linux 6.18 kernel written; the root file system is written at the next boot."
  return 0
}

# do_apply's EXIT trap, with the subshell's exit code. A failure is recorded (its last line, then
# state=failed) before the flag goes: hub_daemon reads "running" without the flag as "idle", and
# pushes the update state to its clients (the WebSocket, MQTT), which would take a short "idle"
# between running and failed for the end of a good update. Killed in the kernel step, the flag
# stays: apply_locked waits for the writer, then records the failure and removes the flag.
apply_exit() {
  rm -f $INSTALLING 2>/dev/null
  pending_drop
  rm -rf "$TMPDIR" 2>/dev/null
  if [ "$1" != 0 ]; then
    [ -e /tmp/harmony_kernel_step ] && return 0
    plugins_back
    led_restore
    echo "[-] The software update ended with exit code $1."
    set_update_state failed
  fi
  rm -f /tmp/hub_updating.flag 2>/dev/null
}

do_apply() {
  touch /tmp/hub_updating.flag 2>/dev/null || true
  set_update_state running
  TMPDIR="/tmp/ota_update"
  # (a staged system image copy that was not used, kernel6_fetch: apply_locked removes it when the
  # update fails, also after a kill -9 that skips this trap)
  trap 'apply_exit $?' EXIT
  # A kill ends the install (the installed files stay the old ones)
  trap 'exit 1' INT TERM
  echo "[*] Starting software update from ${REPO}..."
  LOCAL_VER=$(get_local_version)
  
  rm -rf "$TMPDIR" 2>/dev/null
  mkdir -p "$TMPDIR"

  if [ "$DEV_CHANNEL" = 1 ] && ! fetch_usable; then
    echo "[-] The ${UPDATE_CHANNEL} channel needs the certificate check (hub_fetch, its library and the CA bundle). Nothing was changed."
    return 1
  fi

  # 1. Fetch and verify the signed release manifest; its version is the version installed. On a
  # development channel also the key that signed it (a release, or this channel's build)
  NEW_CLASS=release
  if [ "$DEV_CHANNEL" = 1 ]; then
    _vc=$(fetch_signed_manifest "$TMPDIR" class)
    _rc=$?
    NEW_VER="${_vc%% *}"
    NEW_CLASS="${_vc##* }"
  else
    NEW_VER=$(fetch_signed_manifest "$TMPDIR")
    _rc=$?
  fi
  if [ $_rc -ne 0 ] || [ -z "$NEW_VER" ]; then
    echo "[-] Update refused: no valid release signature from ${REPO}. Nothing was changed."
    return 1
  fi
  if [ "$NEW_CLASS" = dev ]; then
    echo "[+] Manifest v${NEW_VER} signed by the development key for the ${UPDATE_CHANNEL} channel."
  else
    NEW_CLASS=release
    echo "[+] Release manifest v${NEW_VER} signed by a release key."
  fi

  # A release made for the release bundle only (signed: scripts/publish_ota.py --install-tool-only)
  if grep -q '"ota_installable": *false' "$TMPDIR/manifest.json" 2>/dev/null; then
    echo "[-] v${NEW_VER} is not installed as an online update: install it with the release bundle (https://github.com/Harmony-NG/harmony-ng/releases/tag/v${NEW_VER}). Nothing was changed."
    return 1
  fi

  # An update on trial, or being undone (update_trial.sh)
  if [ -f "$TRIAL" ] && _why=$(sh "$TRIAL" refuses "$NEW_VER"); then
    echo "[-] $_why"
    return 1
  fi

  # Major version guard
  LOCAL_MAJOR=$(echo "$LOCAL_VER" | cut -d. -f1)
  NEW_MAJOR=$(echo "$NEW_VER" | cut -d. -f1)
  if [ -n "$LOCAL_MAJOR" ] && [ -n "$NEW_MAJOR" ] && [ "$LOCAL_MAJOR" != "$NEW_MAJOR" ]; then
    if [ -x /data/harmony/bin/hub_daemon ] && [ "$LOCAL_MAJOR" = "1" ]; then
      LOCAL_VER="2.0.0"
      LOCAL_MAJOR="2"
      echo "2.0.0" > /data/harmony/VERSION 2>/dev/null || true
    else
      echo "[-] v${NEW_VER} is a new major version: install it with the release bundle (https://github.com/Harmony-NG/harmony-ng/releases/tag/v${NEW_VER}). Nothing was changed."
      return 1
    fi
  fi

  # Guard against update to lower or equal version
  # (an earlier apply of this version did not write the kernel, apply_kernel6: the same version,
  # which the restarted daemon already recorded, may run again; an older one never. The retry
  # mark counts only for the version it names: one that names neither the running version nor
  # this release was left by another version, which deploy_hub.py or a restore put on since, and
  # goes)
  _retry=$(cat /data/harmony/kernel_retry 2>/dev/null)
  if [ -e /data/harmony/kernel_retry ] && [ "${_retry#v}" != "${LOCAL_VER#v}" ] && [ "${_retry#v}" != "${NEW_VER#v}" ]; then
    rm -f /data/harmony/kernel_retry 2>/dev/null
    _retry=""
  fi
  # Newer, or (offer_rule) back from a development build to a release, or a build of the
  # development channel chosen right after the change (only a manifest that the development key
  # signed for this channel: an older release served there never rides the marker)
  _offer=$(offer_rule "$NEW_VER" "$LOCAL_VER")
  [ "$_offer" = switch ] && [ "$NEW_CLASS" != dev ] && _offer=""
  if [ -z "$_offer" ] && \
     { { [ ! -e /tmp/harmony_kernel_incomplete ] && [ -z "$_retry" ]; } || \
       [ "${NEW_VER#v}" != "${LOCAL_VER#v}" ]; }; then
    if [ "$DEV_CHANNEL" = 1 ] && is_version_newer "$LOCAL_VER" "$NEW_VER"; then
      echo "[-] The ${UPDATE_CHANNEL} build v${NEW_VER} is older than the installed v${LOCAL_VER}: go back to the stable channel first, or ask for a new build. Aborting update."
    else
      echo "[-] Remote version v${NEW_VER} is not newer than current v${LOCAL_VER}. Aborting update."
    fi
    return 1
  fi
  [ "$_offer" = return ] && echo "[*] Back from the development build v${LOCAL_VER} to the release v${NEW_VER}."

  echo "[*] Updating Hub from v${LOCAL_VER} to v${NEW_VER}..."
  led_updating
  # plugin programs an earlier run left in RAM (killed before it put them back)
  plugins_back

  # The Linux 6.18 system image first: its download, check and room before anything is installed
  # files no page loads take room the checks below would miss (kernel6_fetch, install_room_check)
  prune_www
  if ! kernel6_fetch; then
    rm -rf "$TMPDIR" 2>/dev/null
    return 1
  fi

  # Never leave Hub binaries of another platform on the running root file system (see platform_guard)
  if ! platform_guard; then
    rm -rf "$TMPDIR" 2>/dev/null
    return 1
  fi

  # 2. Attempt unified RAM bundle update (hub_ota.tar.gz)
  OTA_BUNDLE_OK=0
  echo "[*] Checking for unified Hub package (hub_ota.tar.gz)..."
  if download_retry "${REPO}/hub_ota.tar.gz?_=${TIMESTAMP}" "$TMPDIR/hub_ota.tar.gz" 35 3 signed; then
    echo "[+] Downloaded unified OTA package to RAM ($TMPDIR/hub_ota.tar.gz)."

    # The package must match the SHA-256 in the signed manifest
    if ! verify_files "hub_ota.tar.gz=$TMPDIR/hub_ota.tar.gz"; then
      echo "[-] hub_ota.tar.gz does not match the signed manifest. Aborting update, nothing was changed."
      rm -rf "$TMPDIR" 2>/dev/null
      return 1
    fi
    echo "[+] hub_ota.tar.gz matches the signed manifest."

    mkdir -p "$TMPDIR/pkg" 2>/dev/null
    if $TAR -xzf "$TMPDIR/hub_ota.tar.gz" -C "$TMPDIR/pkg/" 2>/dev/null; then
      # Free the compressed archive from tmpfs before install_room_check and install_bundle
      rm -f "$TMPDIR/hub_ota.tar.gz" 2>/dev/null
      # The package must fit on each partition (also beside a staged system image,
      # kernel6_fetch): otherwise the install would stop half way on every try (v3.1.0 to v3.1.1:
      # /cache/bin/busybox.new on a /cache full of the icon archive). Nothing installed yet;
      # apply_locked removes a staged copy.
      if ! install_room_check "$TMPDIR/pkg" || ! kernel6_store; then
        rm -rf "$TMPDIR" 2>/dev/null
        return 1
      fi
      # Verified: prepare the flash (nothing is touched before this point)
      mkdir -p /data/harmony/bin /cache/bin /cache/www 2>/dev/null
      # Prune redundant/bloated binaries to ensure flash space
      rm -f /cache/bin/hub_portal /cache/bin/hub_dhcpd /cache/bin/hub_sntp 2>/dev/null || true
      led_keep
      echo "[*] Writing the package files beside the installed ones..."
      if ! install_bundle "$TMPDIR/pkg"; then
        rm -rf "$TMPDIR" 2>/dev/null
        echo "[-] Software update stopped: a file could not be written to flash. The installed programs were not changed: free space and run the update again."
        return 1
      fi

      # D. WebUI -> /cache/www/ (clean old hashed assets first to prevent flash fill-up). Before the
      # programs switch: when it fails, the old programs stay
      if [ -d "$TMPDIR/pkg/www" ]; then
        if [ -d /data/harmony/www ] && [ ! -L /data/harmony/www ]; then
          rm -rf /data/harmony/www 2>/dev/null || true
        fi
        ln -sfn /cache/www /data/harmony/www 2>/dev/null || true
        rm -f /cache/www/assets/index-*.js* /cache/www/assets/web-*.js* /cache/www/assets/index-*.css* 2>/dev/null || true
        rm -rf /cache/www/assets/icons 2>/dev/null || true
        # the new app (/app/) comes whole with the web UI: its old hashed bundles go with the folder,
        # and a web UI without it (an older version) leaves no app newer than itself
        rm -rf /cache/www/app 2>/dev/null || true
        if cp -rf "$TMPDIR/pkg/www/"* /cache/www/ 2>/dev/null; then
          # Prune raw uncompressed assets where .gz exists to save flash
          for f in /cache/www/assets/*.js /cache/www/assets/*.css /cache/www/index.html; do
            [ -f "${f}.gz" ] && rm -f "$f" 2>/dev/null || true
          done
          rm -f /cache/www/assets/*.png.gz /cache/www/*.png.gz 2>/dev/null || true
          echo "[+] WebUI bundle updated in /cache/www (raw files pruned, .gz preserved)."
        else
          echo "[-] WebUI bundle could not be copied to /cache/www (flash full?)."
          rm -rf "$TMPDIR" 2>/dev/null
          echo "[-] Software update stopped: the installed programs were not changed, but the web UI may be incomplete. Free space and run the update again."
          return 1
        fi
      fi

      if [ -n "$STAGE" ]; then
        # the staged set is whole: the mark rc.sh moves it by, written last
        if ! { echo "$NEW_PLATFORM" > "$STAGE/platform"; } 2>/dev/null; then
          rm -rf "$TMPDIR" 2>/dev/null
          echo "[-] $STAGE/platform could not be written (flash full?). Version not changed: free space and run the update again."
          return 1
        fi
        echo "[+] Programs for ${NEW_PLATFORM} staged in $STAGE_DIR."
      fi

      # E. Every file is on flash: the new programs and scripts take their place together
      led_keep
      if ! switch_files; then
        rm -rf "$TMPDIR" 2>/dev/null
        return 1
      fi
      if [ -z "$STAGE" ]; then
        if [ -f "$TMPDIR/pkg/bin/hub_util" ]; then
          link_hub_util
        fi
        link_dropbear "$(pkg_dropbear "$TMPDIR/pkg")"
      fi
      # The package no longer has the recovery access point: its script, settings and the
      # hub_util links it used go (one still running stops at the next reboot)
      rm -f /data/harmony/recovery_ap.sh /data/harmony/scripts/recovery_ap.sh /data/harmony/bin/recovery_ap.sh \
            /data/harmony/recovery_ap.conf /data/harmony/bin/hub_portal /data/harmony/bin/hub_dhcpd \
            /data/harmony/bin/hub_sync /data/harmony/bin/sync /cache/bin/sync \
            /data/harmony/bin/mknod /data/harmony/bin/register_ehci /data/harmony/bin/eth_fix 2>/dev/null || true
      for b in $BUNDLE_BINS; do
        [ -f "$TMPDIR/pkg/bin/$b" ] && rm -f "/cache/bin/$b" 2>/dev/null
      done

      # Install extended BusyBox applets strictly to /cache/bin (/bin/sh is NEVER touched). Not
      # on the Linux 6.18 system (/cache/bin/busybox is a link to its /bin/busybox, whose applets
      # are in /bin, /sbin and /usr/bin already: init.sh removes the links in /cache/bin)
      rm -f /data/bin/sh /data/bin/ash /data/bin/busybox 2>/dev/null || true
      if [ -x /cache/bin/busybox ] && [ ! -L /cache/bin/busybox ]; then
        # Links to busybox in /usr/bin (older deploys) and of removed applets in /cache/bin go
        _bb=/cache/bin/busybox
        for _l in /usr/bin/* /cache/bin/*; do
          [ -L "$_l" ] && [ "$($_bb readlink "$_l" 2>/dev/null)" = "$_bb" ] && rm -f "$_l" 2>/dev/null || true
        done
        $_bb --install -s /cache/bin 2>/dev/null || true
        ln -sf /cache/bin/busybox /data/harmony/bin/busybox 2>/dev/null || true
      fi

      # F. Icons archive -> /cache/icons.tar.gz or the USB stick (staged above)
      if [ -f "$TMPDIR/pkg/icons.tar.gz" ]; then
        _icons=$(icons_dest)
        if [ -n "$_icons" ]; then
          rm -f /data/harmony/icons.tar.gz 2>/dev/null || true
          ln -sf "$_icons" /data/harmony/icons.tar.gz 2>/dev/null || true
          echo "[+] Icons archive linked from $_icons."
        fi
      fi

      OTA_BUNDLE_OK=1
    fi
    rm -rf "$TMPDIR/hub_ota.tar.gz" "$TMPDIR/pkg" 2>/dev/null
  fi

  # 3. Fallback to individual asset download if unified bundle missing (not for a crossing: its
  # programs are staged from the package only)
  OTA_FALLBACK_OK=0
  if [ "$OTA_BUNDLE_OK" != "1" ] && [ -n "$STAGE" ]; then
    rm -rf "$TMPDIR" 2>/dev/null
    echo "[-] hub_ota.tar.gz could not be downloaded or unpacked, and a crossing to ${NEW_PLATFORM} needs it. Version not changed: run the update again."
    return 1
  fi
  if [ "$OTA_BUNDLE_OK" != "1" ]; then
    echo "[*] Falling back to modular asset download..."
    FB_FILES=""
    if download_retry "${REPO}/www.tar.gz?_=${TIMESTAMP}" "$TMPDIR/www.tar.gz" 30 3 signed; then
      FB_FILES="$FB_FILES www.tar.gz=$TMPDIR/www.tar.gz"
    fi
    FB_BINS=""
    FB_MISSING=""
    for b in hub_util hub_daemon hub_fetch hub_rf hub_btstack; do
      if download_retry "${REPO}/bin/mips/${b}?_=${TIMESTAMP}" "$TMPDIR/$b" 30 3 signed; then
        FB_FILES="$FB_FILES bin/mips/$b=$TMPDIR/$b"
        FB_BINS="$FB_BINS $b"
      elif grep -q "\"bin/mips/$b\"" "$TMPDIR/manifest.json" 2>/dev/null; then
        FB_MISSING="$FB_MISSING $b"
      fi
    done
    FB_LIB=""
    if grep -q '"lib/libbearssl.so.0"' "$TMPDIR/manifest.json" 2>/dev/null; then
      if download_retry "${REPO}/lib/libbearssl.so.0?_=${TIMESTAMP}" "$TMPDIR/libbearssl.so.0" 30 3 signed; then
        FB_FILES="$FB_FILES lib/libbearssl.so.0=$TMPDIR/libbearssl.so.0"
        FB_LIB=1
      else
        FB_MISSING="$FB_MISSING libbearssl.so.0"
      fi
    fi
    # Every downloaded file must match the signed manifest before any of them is installed
    # shellcheck disable=SC2086
    if [ -z "$FB_FILES" ] || ! verify_files $FB_FILES; then
      echo "[-] Downloaded files missing or not matching the signed manifest. Aborting update, nothing was changed."
      rm -rf "$TMPDIR" 2>/dev/null
      return 1
    fi
    # Every binary the release lists, and hub_daemon in any case, must be installed together
    case " $FB_BINS " in *" hub_daemon "*) ;; *) FB_MISSING="$FB_MISSING hub_daemon" ;; esac
    if [ -n "$FB_MISSING" ]; then
      echo "[-] Could not download:$FB_MISSING. Aborting update, nothing was changed."
      rm -rf "$TMPDIR" 2>/dev/null
      return 1
    fi
    # The same room check as the package (install_room_check), on the downloads laid out as a
    # package in RAM: the web UI is unpacked over the old one here, nothing removed first
    FB_PKG="$TMPDIR/fb"
    mkdir -p "$FB_PKG/bin" 2>/dev/null
    for b in $FB_BINS; do
      ln "$TMPDIR/$b" "$FB_PKG/bin/$b" 2>/dev/null || cp "$TMPDIR/$b" "$FB_PKG/bin/$b"
    done
    if [ -n "$FB_LIB" ]; then
      mkdir -p "$FB_PKG/lib" 2>/dev/null
      ln "$TMPDIR/libbearssl.so.0" "$FB_PKG/lib/libbearssl.so.0" 2>/dev/null || \
        cp "$TMPDIR/libbearssl.so.0" "$FB_PKG/lib/libbearssl.so.0"
    fi
    if [ -f "$TMPDIR/www.tar.gz" ]; then
      mkdir -p "$FB_PKG/www" 2>/dev/null
      $TAR -xzf "$TMPDIR/www.tar.gz" -C "$FB_PKG/www" 2>/dev/null || rm -rf "$FB_PKG/www"
    fi
    if ! install_room_check "$FB_PKG" over || ! kernel6_store; then
      rm -rf "$TMPDIR" 2>/dev/null
      return 1
    fi
    rm -rf "$FB_PKG/www" 2>/dev/null
    # Verified: prepare the flash (nothing is touched before this point)
    mkdir -p /data/harmony/bin /cache/bin /cache/www 2>/dev/null
    # Prune redundant/bloated binaries to ensure flash space
    rm -f /cache/bin/hub_portal /cache/bin/hub_dhcpd /cache/bin/hub_sntp 2>/dev/null || true
    for b in $FB_BINS; do
      link_kept "$TMPDIR/$b" "/data/harmony/bin/$b" "$FB_PKG" && continue
      if ! pend_file "$TMPDIR/$b" "/data/harmony/bin/$b" 755; then
        rm -rf "$TMPDIR" 2>/dev/null
        echo "[-] Software update stopped: a file could not be written to flash. The installed programs were not changed: free space and run the update again."
        return 1
      fi
    done
    if [ -n "$FB_LIB" ]; then
      mkdir -p "$HUB_LIB" 2>/dev/null
      if ! pend_file "$TMPDIR/libbearssl.so.0" "$HUB_LIB/libbearssl.so.0" 755; then
        rm -rf "$TMPDIR" 2>/dev/null
        echo "[-] Software update stopped: a file could not be written to flash. The installed programs were not changed: free space and run the update again."
        return 1
      fi
    fi
    if [ -f "$TMPDIR/www.tar.gz" ]; then
      mkdir -p /cache/www 2>/dev/null
      [ -d /data/harmony/www ] && [ ! -L /data/harmony/www ] && rm -rf /data/harmony/www 2>/dev/null || true
      ln -sfn /cache/www /data/harmony/www 2>/dev/null || true
      # Unpacked in RAM, then file by file (install_file): a failed write leaves each installed file
      # whole. The start pages go last, so they never name a script that is not there
      mkdir -p "$FB_PKG/www" 2>/dev/null
      FB_WWW_OK=0
      if $TAR -xzf "$TMPDIR/www.tar.gz" -C "$FB_PKG/www" 2>/dev/null; then
        (cd "$FB_PKG/www" && find . -type f) | sed 's#^\./##' > "$TMPDIR/www.names"
        {
          grep -vxE '(app/)?index\.html(\.gz)?' "$TMPDIR/www.names"
          grep -xE '(app/)?index\.html(\.gz)?' "$TMPDIR/www.names"
        } > "$TMPDIR/www.order"
        [ -s "$TMPDIR/www.order" ] && FB_WWW_OK=1
        while read -r _wf; do
          case "$_wf" in */*) mkdir -p "/cache/www/${_wf%/*}" 2>/dev/null ;; esac
          install_file "$FB_PKG/www/$_wf" "/cache/www/$_wf" 644 || { FB_WWW_OK=0; break; }
        done < "$TMPDIR/www.order"
      fi
      if [ "$FB_WWW_OK" = 1 ]; then
        # The files of the old app (/app/) that the new web UI does not have go only now: after a
        # failed install the Hub still needs them (the room check counts them as kept)
        [ -d /cache/www/app ] && (cd /cache/www && find app -type f 2>/dev/null) | while read -r _wf; do
          grep -qxF "$_wf" "$TMPDIR/www.names" || rm -f "/cache/www/$_wf" 2>/dev/null
        done
        grep -q '^app/' "$TMPDIR/www.names" || rm -rf /cache/www/app 2>/dev/null || true
        echo "[+] WebUI bundle updated in /cache/www."
      else
        rm -rf "$TMPDIR" 2>/dev/null
        echo "[-] WebUI bundle could not be unpacked to /cache/www (flash full?)."
        echo "[-] Software update stopped: the installed programs were not changed. Free space and run the update again."
        return 1
      fi
      rm -rf "$FB_PKG/www" "$TMPDIR/www.names" "$TMPDIR/www.order" 2>/dev/null
      rm -f "$TMPDIR/www.tar.gz"
    fi
    # every file is on flash: the new programs take their place together, as in the package path
    if ! switch_files; then
      rm -rf "$TMPDIR" 2>/dev/null
      return 1
    fi
    for b in $FB_BINS; do
      rm -f "/cache/bin/$b" 2>/dev/null || true
    done
    case " $FB_BINS " in *" hub_util "*) link_hub_util ;; esac
    OTA_FALLBACK_OK=1
  fi

  # 5. Check if update succeeded before recording version
  if [ "$OTA_BUNDLE_OK" != "1" ] && [ "$OTA_FALLBACK_OK" != "1" ]; then
    echo "[-] Software update failed: could not download packages."
    return 1
  fi

  # 6. The Linux 6.18 system image, on a Hub that runs it (needs a reboot). Before the version
  # is recorded: a failed kernel write fails the update, and running it again retries.
  K6_REBOOT=0
  apply_kernel6
  case $? in
    0) K6_REBOOT=1 ;;
    2|3)
      rm -rf "$TMPDIR" 2>/dev/null
      # (the staged programs never run under the old root file system: apply_kernel6 removed the
      # root file system, and apply_locked removes the stage with it)
      # the services again (no reboot!): the web UI shows the error. As at the normal end, not in
      # the middle of an activity switch
      wait_activity_switch
      plugins_back
      led_restore
      rm -f /tmp/harmony_stop 2>/dev/null
      restart_services
      return 1
      ;;
  esac

  # 6b. Record new version (Hub and remote version metadata), only after a complete install. An
  # earlier apply that left the kernel unwritten but whole is settled now (its retry mark goes;
  # an incomplete kernel keeps its mark until a kernel is written)
  rm -f /data/harmony/kernel_retry 2>/dev/null
  # the one-shot marker of a channel change is used (offer_rule): later builds must be newer
  rm -f /data/harmony/update_channel_switch 2>/dev/null
  # the notice of an update the Hub went back from (update_trial.sh)
  rm -f /data/harmony/update_rolled_back 2>/dev/null
  # The platform of the programs in /data/harmony (init.sh starts none on a root file system of
  # another one); after a crossing rc.sh writes it when it puts the staged programs in place
  if [ -z "$STAGE" ] && [ "$(cat /data/harmony/platform 2>/dev/null)" != "$NEW_PLATFORM" ]; then
    { echo "$NEW_PLATFORM" > /data/harmony/platform.new && mv -f /data/harmony/platform.new /data/harmony/platform; } 2>/dev/null ||
      echo "[!] Could not record platform ${NEW_PLATFORM} in /data/harmony/platform."
  fi
  # A development build: its channel and commit from the signed manifest (the release_url of a
  # branch channel links to that commit); a release has none
  rm -f /data/harmony/installed_build 2>/dev/null
  if [ "$NEW_CLASS" = dev ]; then
    _bsha=$(sed -n 's/.*"sha": *"\([0-9a-f]*\)".*/\1/p' "$TMPDIR/manifest.json" | awk 'NR == 1')
    case "$_bsha" in *[!0-9a-f]*|"") _bsha="" ;; esac
    if [ ${#_bsha} -eq 40 ]; then
      printf 'version=%s\nchannel=%s\nsha=%s\n' "$NEW_VER" "$UPDATE_CHANNEL" "$_bsha" > /data/harmony/installed_build.new && \
        mv -f /data/harmony/installed_build.new /data/harmony/installed_build
    fi
  fi
  if ! { echo "$NEW_VER" > /data/harmony/VERSION.new && mv -f /data/harmony/VERSION.new /data/harmony/VERSION; }; then
    rm -f /data/harmony/VERSION.new 2>/dev/null
    echo "[-] Could not record version v${NEW_VER} in /data/harmony/VERSION."
  fi
  echo "$NEW_VER" > /etc/harmony_version 2>/dev/null || true
  echo "$NEW_VER" > /data/harmony/latest_version
  echo "$NEW_VER" > /data/harmony/remote_ui.version 2>/dev/null || true
  rm -f /data/harmony/update_available.flag /data/harmony/remote_ui.ota.gz /cache/remote_ui.ota.gz \
        /data/harmony/elite_ui.ota.gz /data/harmony/elite_ui.version /cache/elite_ui.ota.gz 2>/dev/null || true
  # What a reboot cleared and a services restart keeps: the icons extracted from the old
  # icons.tar.gz (the new hub_daemon extracts them again when the folder is missing) and a remote
  # image of the old version that hub_rf kept for a resume (sent unverified once its manifest is gone)
  rm -rf /tmp/www/assets/icons /tmp/remote_ui.ota.gz /tmp/remote_manifest.json /tmp/remote_manifest.json.sig \
         /tmp/remote_ui.ota.channel /tmp/remote_ui-shared.ota.gz /tmp/remote_ui-shared.ota.channel 2>/dev/null || true

  cleanup_stale

  # 7. Clean up temporary directory
  rm -rf "$TMPDIR" 2>/dev/null

  # 7. Sync filesystem
  /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true

  wait_activity_switch
  # Plugin programs moved to RAM go back with the services stopped: until the old programs exit,
  # the flash they took is not free again (the new ones were written beside them)
  if [ -f "$PLUGIN_MARK" ]; then
    [ -x /data/harmony/init.sh ] && /data/harmony/init.sh stop >/dev/null 2>&1 </dev/null
    plugins_back
  fi
  # As build/deploy_hub.py: restarting the services loads the new files, no reboot needed (an
  # update has no kernel modules; a new rcS.local and the network boot itself wait for the next
  # boot; init.sh starts the network monitor again from the new files). Detached, its
  # output to /dev/null: the services must not write into the apply log.
  set_update_state restarting "$NEW_VER"
  if [ -x /data/harmony/init.sh ] && [ "$K6_REBOOT" != 1 ]; then
    echo "[+] Update to v${NEW_VER} applied successfully. Restarting Hub services..."
    rm -f /tmp/harmony_stop "$HUB_LED_BUSY" 2>/dev/null || true
    restart_services
    return 0
  fi
  echo "[+] Update to v${NEW_VER} applied successfully. Initiating safe Hub reboot..."
  if [ -x /data/harmony/safe_reboot.sh ]; then
    /data/harmony/safe_reboot.sh &
  elif [ -x /data/harmony/scripts/safe_reboot.sh ]; then
    /data/harmony/scripts/safe_reboot.sh &
  else
    killall -9 hub_rf hub_btstack hub_daemon 2>/dev/null || true
    sleep 1
    sync 2>/dev/null || true
    sleep 2
    mount -o remount,ro /data 2>/dev/null || true
    mount -o remount,ro /cache 2>/dev/null || true
    (sleep 1 && reboot -f) >/dev/null 2>&1 &
  fi
}

do_fetch_remote_ota() {
  # REMOTE_OTA_IMAGE (from hub_rf): the static image, or the shared-library one for a remote whose
  # root file system has the C library (rf_ota.h). Only these two names. Exit 3: the release's
  # manifest lists no shared-library image (none downloaded; hub_rf takes the static one at once).
  local image="${REMOTE_OTA_IMAGE:-remote_ui.ota.gz}"
  case "$image" in
    remote_ui.ota.gz|remote_ui-shared.ota.gz) ;;
    *) echo "[-] Unknown remote image ${image}."; return 1 ;;
  esac
  local target="/tmp/${image}"
  local manifest="/tmp/remote_manifest.json"
  local sig="/tmp/remote_manifest.json.sig"
  echo "[*] Downloading remote OTA package from ${REPO} to ${target}..."
  rm -f "${target}" "${manifest}" "${sig}"

  # The image is kept only together with its manifest and signature: hub_rf verifies them before
  # it sends anything to the remote, and treats an image without a manifest as staged by hand.
  if download_retry "${REPO}/manifest.json?_=${TIMESTAMP}" "${manifest}" 10 1 signed &&
     download_retry "${REPO}/manifest.json.sig?_=${TIMESTAMP}" "${sig}" 10 1 signed; then
    # a release without the shared-library image (or a source that answers a missing file with a
    # page): not asked for, the static one is
    if [ "$image" != remote_ui.ota.gz ] && ! grep -q "\"bin/arm/${image}\"" "${manifest}"; then
      echo "[*] The release lists no ${image}."
      rm -f "${target}" "${manifest}" "${sig}"
      return 3
    fi
    if download_retry "${REPO}/bin/arm/${image}?_=${TIMESTAMP}" "${target}" 20 1 signed; then
      echo "[+] Remote OTA package downloaded to ${target}."
      return 0
    fi
  fi
  echo "[-] Failed to download the remote OTA package with its signed manifest."
  rm -f "${target}" "${manifest}" "${sig}"
  return 1
}

do_remote_ota() {
  local slot="${1:-1}"
  echo "[*] Triggering RF OTA firmware update for the remote on Slot ${slot}..."

  # Purge any stale flash copies
  rm -f /data/harmony/remote_ui.ota.gz /cache/remote_ui.ota.gz /data/harmony/elite_ui.ota.gz /cache/elite_ui.ota.gz 2>/dev/null || true

  # Trigger hub_rf OTA endpoint on port 8092 (hub_rf downloads, verifies manifest, and streams)
  res=$($WGET -qO- --post-data '' "http://127.0.0.1:8092/api/rf/ota-start?slot=${slot}" 2>/dev/null || true)
  echo "Response: $res"
  
  if echo "$res" | grep -q '"ok":true'; then
    echo "[+] RF OTA started! Streaming firmware chunks over CC2544 RF..."
    while true; do
      sleep 2
      st=$($WGET -qO- "http://127.0.0.1:8092/api/rf/ota-status" 2>/dev/null || true)
      if echo "$st" | grep -q '"status":3'; then
        echo "    Preparing / downloading remote firmware..."
      elif echo "$st" | grep -q '"in_progress":true'; then
        sent=$(echo "$st" | grep -o '"sent_bytes":[0-9]*' | cut -d':' -f2)
        total=$(echo "$st" | grep -o '"total_bytes":[0-9]*' | cut -d':' -f2)
        echo "    Progress: ${sent}/${total} bytes..."
      elif echo "$st" | grep -q '"status":2'; then
        echo "[+] Remote OTA complete! Remote is verifying and rebooting."
        break
      elif echo "$st" | grep -q '"status":-1'; then
        echo "[-] Remote OTA failed: $st"
        break
      else
        echo "Status: $st"
        break
      fi
    done
  else
    echo "[-] Could not initiate RF OTA on slot ${slot}."
    # BusyBox wget prints no body for an error status: the 409 needs_usb shows in the status
    if $WGET -qO- "http://127.0.0.1:8092/api/rf/status" 2>/dev/null | tr '{' '\n' | grep "\"slot\":${slot}," | grep -q '"needs_usb":true'; then
      echo "[-] The remote on slot ${slot} runs a version older than 2.4.0, which cannot install an RF update: update it once over USB (remote/deploy_remote.py)."
    fi
    return 1
  fi
}

# repair-tls: hub_fetch and libbearssl.so.0 of the installed release, when missing. The update.sh of
# v2.5.3 and older installs neither (its file list predates them) and keeps running from its old
# file during the update that brings this one, so such a Hub has neither until it is repaired
# here: init.sh runs this at start when either is missing. Only files of the installed version
# are taken (a newer release brings them with its own update), checked like an update: the
# signature of the manifest, then the SHA-256 of each file against it.
do_repair_tls() {
  _want=""
  [ -x "$HUB_FETCH" ] && [ -s "$HUB_FETCH" ] || _want="$_want bin/mips/hub_fetch"
  [ -s "$HUB_LIB/libbearssl.so.0" ] || _want="$_want lib/libbearssl.so.0"
  [ -n "$_want" ] || return 0
  LOCAL_VER=$(get_local_version)
  TMPDIR=/tmp/ota_repair
  rm -rf "$TMPDIR" 2>/dev/null
  mkdir -p "$TMPDIR" || return 1
  _man_ver=$(fetch_signed_manifest "$TMPDIR") || { rm -rf "$TMPDIR"; return 1; }
  if [ "${_man_ver#v}" != "${LOCAL_VER#v}" ]; then
    echo "[*] TLS files missing, but ${REPO} holds v${_man_ver#v} (this Hub: v${LOCAL_VER#v}): the update to it installs them."
    rm -rf "$TMPDIR"
    return 0
  fi
  _files=""
  for _f in $_want; do
    if ! grep -q "\"$_f\"" "$TMPDIR/manifest.json" 2>/dev/null; then
      echo "[-] $_f is not in the signed manifest of v${LOCAL_VER#v}: cannot repair it."
      continue
    fi
    download_retry "${REPO}/${_f}?_=${TIMESTAMP}" "$TMPDIR/${_f##*/}" 20 3 signed && _files="$_files $_f=$TMPDIR/${_f##*/}"
  done
  # shellcheck disable=SC2086
  if [ -z "$_files" ] || ! verify_files $_files; then
    echo "[-] TLS files not downloaded or not matching the signed manifest: nothing installed."
    rm -rf "$TMPDIR"
    return 1
  fi
  mkdir -p /data/harmony/bin "$HUB_LIB" 2>/dev/null
  _rc=0
  for _kv in $_files; do
    _f="${_kv%%=*}"
    case "$_f" in
      lib/*) _dst="$HUB_LIB/${_f##*/}" ;;
      *) _dst="/data/harmony/bin/${_f##*/}" ;;
    esac
    if install_file "${_kv#*=}" "$_dst" 755; then
      echo "[+] Installed $_dst (v${LOCAL_VER#v})."
    else
      _rc=1
    fi
  done
  rm -rf "$TMPDIR"
  # done only when both are there: hub_fetch without the library does no TLS either
  if [ ! -x "$HUB_FETCH" ] || [ ! -s "$HUB_LIB/libbearssl.so.0" ]; then
    echo "[-] TLS files still missing after the repair: tried again later."
    _rc=1
  fi
  return $_rc
}

# dev-list: the list of published development builds (index.json of the development branch,
# written by scripts/publish_dev_ota.py) to /tmp/update_dev_index.json, for GET
# /api/update-dev-builds. Not signed: hub_daemon keeps only checked fields of it and the web UIs
# show them as text. Fetched only with the certificate check.
DEV_INDEX=/tmp/update_dev_index.json
do_dev_list() {
  rm -f "$DEV_INDEX" 2>/dev/null
  if ! fetch_usable; then
    echo "[-] The build list needs the certificate check (hub_fetch, its library and the CA bundle)."
    return 1
  fi
  if download_retry "${OTA_DEV}/index.json?_=${TIMESTAMP}" "$DEV_INDEX.tmp" 10 2; then
    mv -f "$DEV_INDEX.tmp" "$DEV_INDEX"
    return 0
  fi
  rm -f "$DEV_INDEX.tmp" 2>/dev/null
  echo "[-] Could not fetch the list of development builds."
  return 1
}

# One apply at a time: every run uses /tmp/ota_update and its exit removes it, so a second
# run (a double click, two browser tabs) deleted the files the first was installing. The lock
# is a directory with the owner's pid and start time; one left by a run that was killed is taken
# over. The start time (field 22 of /proc/<pid>/stat) tells the owner from a later process that
# got the same pid; a lock written without it falls back to the command line.
APPLY_LOCK=/tmp/ota_update.lock
proc_start() {
  sed 's/.*) //' "/proc/$1/stat" 2>/dev/null | awk '{print $20}'
}
apply_lock_owner_runs() {
  # A lock without its pid file belongs to a run between its mkdir and its first write: wait for
  # the file (3 s) before taking the lock over, or both runs would hold it
  _w=0
  while [ ! -s "$APPLY_LOCK/pid" ] && [ -d "$APPLY_LOCK" ] && [ $_w -lt 3 ]; do
    sleep 1
    _w=$((_w + 1))
  done
  _owner=$(cat "$APPLY_LOCK/pid" 2>/dev/null)
  _start=$(cat "$APPLY_LOCK/start" 2>/dev/null)
  [ -n "$_owner" ] && [ -d "/proc/$_owner" ] || return 1
  if [ -n "$_start" ]; then
    [ "$(proc_start "$_owner")" = "$_start" ]
  else
    grep -q 'update.sh' "/proc/$_owner/cmdline" 2>/dev/null
  fi
}
apply_locked() {
  # The rescue boot of a Hub with its data on a USB stick (the stick is not there): /data is the
  # flash's old copy. Programs of this root file system that a crossing staged wait for the boot
  # with the stick (rc.sh): an update here would put its own into that copy and drop the stage,
  # and the stick's programs would stay the ones of the other platform, which do not run.
  if [ -e /cache/kernel6/usb-missing ] && { [ -d "$STAGE_DIR" ] || [ -d "$STAGE_DIR.old" ]; }; then
    echo "[-] The Hub's USB stick is missing, and programs of the last update wait for it ($STAGE_DIR): no update before the Hub has started with the stick. If the stick is in and its driver package is missing, install the release again from a PC (tools/install_kernel6.py). Nothing was changed."
    return 1
  fi
  if ! mkdir "$APPLY_LOCK" 2>/dev/null; then
    if apply_lock_owner_runs; then
      echo "[-] Another software update is running (pid $_owner); not starting a second one."
      return 1
    fi
    rm -rf "$APPLY_LOCK" 2>/dev/null
    if ! mkdir "$APPLY_LOCK" 2>/dev/null; then
      echo "[-] Another software update is starting; not starting a second one."
      return 1
    fi
  fi
  echo "$$" > "$APPLY_LOCK/pid"
  proc_start $$ > "$APPLY_LOCK/start"
  # the id hub_daemon wrote with state=running for this apply, else a new one; set here, before the
  # subshell, so that its EXIT trap and the kill -9 branch below record the same id
  if valid_update_run "$HARMONY_UPDATE_RUN"; then UPDATE_RUN=$HARMONY_UPDATE_RUN; else UPDATE_RUN=$(new_update_run); fi
  unset HARMONY_UPDATE_RUN
  # A whole update.sh stopped inside stage_commit (killall update.sh: the parent has no trap, so
  # the branch below never ran) left stage.old without a stage: it is the pending root's again,
  # before platform_guard reads its record
  stage_recover
  # An update killed whole (no trap ran) and no restart since: a switch it had begun is finished,
  # the new files it had only written go. Not the switch with which the Hub goes back right now.
  _why=""
  if [ -e "$SWITCH_LIST" ] && ! { [ -f "$TRIAL" ] && _why=$(sh "$TRIAL" refuses); }; then
    [ -f /data/harmony/finish_install.sh ] && sh /data/harmony/finish_install.sh
    [ -e "$SWITCH_LIST" ] &&
      _why="The files of the last update could not all be put in place: restart the Hub, which finishes it, then run the update again."
  fi
  if [ -n "$_why" ]; then
    echo "[-] $_why"
    set_update_state failed
    rm -f /tmp/hub_updating.flag 2>/dev/null
    rm -rf "$APPLY_LOCK" 2>/dev/null
    return 1
  fi
  pending_drop
  ( do_apply )
  _rc=$?
  # A kill -9 of the subshell skips its EXIT trap: the flag must not stay behind (a running update
  # for 30 minutes), nor the package in RAM (an OOM kill is the likely cause), nor the staged
  # system image copy (up to 4 MB of flash, kernel6_fetch), nor the new files beside the installed
  # ones. The last "[-]" line says it ended (a
  # TERM prints none of its own).
  if [ $_rc -ne 0 ]; then
    pending_drop
    # died inside the kernel step: the lock stays until a running writer ended
    [ -e /tmp/harmony_kernel_step ] && kernel6_killed
    # the EXIT trap (apply_exit) recorded the failure, unless it was skipped (kill -9) or left it
    # for after the kernel step: the state first, then the flag (never "idle" in between)
    if ! grep -q '^state=failed' "$UPDATE_STATE" 2>/dev/null; then
      echo "[-] The software update ended with exit code $_rc."
      set_update_state failed
    fi
    rm -f /tmp/hub_updating.flag 2>/dev/null
    k6_tmp_drop
    rm -rf /tmp/ota_update 2>/dev/null
    # programs staged for a crossing that did not reach stage_commit; a committed stage without
    # its root file system (apply_kernel6 removed it): nothing would ever move them. A pending
    # root keeps its own stage.
    stage_recover
    if [ -e /cache/kernel6/rootfs.sqfs ]; then
      rm -rf "$STAGE_DIR.new" 2>/dev/null
    elif [ -d "$STAGE_DIR" ] && [ "$(cat "$STAGE_DIR/platform" 2>/dev/null)" = "$ROM_PLATFORM" ]; then
      # this root's own stage, which its first boot could not install whole (rc.sh finishes it)
      rm -rf "$STAGE_DIR.new" 2>/dev/null
    else
      stage_drop
    fi
  fi
  rm -rf "$APPLY_LOCK" 2>/dev/null
  return $_rc
}

# --- Kernel module packages (docs/KERNEL_PACKAGES.md) ---
# Drivers the Linux 6.18 root file system leaves out (build/kernel6/packages.list: usb-storage with
# mke2fs, usb-wifi with firmware), published with each release as kernel6/pkg/<name>.tar.gz and
# covered by its signed manifest like every other file. A package fits only the kernel build it
# came from (no MODVERSIONS; the kernel exports only the symbols its own build's modules use):
# its PACKAGE file names that build, and the root file system names its own in
# /usr/lib/kernel6/kpkg.build. Installed: /cache/kernel6/pkg/<build>/<name>/ (on flash also when
# /cache is on a USB stick: init loads the usb-storage package before the stick is there), where
# modprobe.sh, usb_storage.sh and rc.sh find it. .sha256 in it: the manifest's SHA-256 of the
# tarball it came from.
#   kpkg-install NAME   fetch and install the package of the running system, from the official
#                       branch or source that holds the release of this kernel build (kpkg_find).
#                       It is remembered (/cache/kernel6/kpkg-wanted), so updates bring it along
#                       when there is room. Exit 4: the sources hold only a newer release
#                       (update_required: an update installs the package with the new system)
#   kpkg-remove NAME    remove it (not usb-storage while the data are on a stick, nor one in use)
#   kpkg-sync           the packages this Hub uses, for the root file system an update staged for
#                       the next boot (safe_reboot.sh runs it: an update.sh that did not know
#                       packages applied that update); nothing when apply_kernel6 did it already.
#                       Exit 1: a package the Hub cannot do without is not there
#   kpkg-status         build=, then "<name> installed|available" per package
KPKG_DIR=/cache/kernel6/pkg
KPKG_INDEX=/usr/lib/kernel6/kpkg.index
KPKG_BUILD=$(tr -d '\r\n ' 2>/dev/null < /usr/lib/kernel6/kpkg.build)
case "$KPKG_BUILD" in *[!0-9a-f]*) KPKG_BUILD="" ;; esac
KPKG_WANTED_FILE=/cache/kernel6/kpkg-wanted
KPKG_KB=0
KPKG_NEW=""
KPKG_STORED=""
KPKG_FAILED=""

kpkg_name_ok() {
  case "$1" in ''|-*|*[!a-z0-9-]*) return 1 ;; esac
  return 0
}

# kpkg_field FILE KEY: KEY's value in a PACKAGE file
kpkg_field() {
  sed -n "s/^$2=//p" "$1" 2>/dev/null | sed -n 1p
}

# kpkg_manifest_sha FILE: the SHA-256 the signed manifest in $TMPDIR gives FILE (one key per line,
# as scripts/publish_ota.py writes it). Only to skip a download: verify_files decides.
kpkg_manifest_sha() {
  awk -v k="\"$1\"" 'index($0, k) { f = 1 } f && /"sha256"/ { sub(/.*"sha256"[: ]*"/, ""); sub(/".*/, ""); print; exit }' \
    "$TMPDIR/manifest.json" 2>/dev/null
}

# kpkg_flash_kb NAME: what the package of the release in $TMPDIR takes on JFFS2 (zlib per 4 KB
# block: the size of its tarball and a quarter, as flash_bytes), plus node headers
kpkg_flash_kb() {
  _kfk=$(kpkg_manifest_kb "kernel6/pkg/$1.tar.gz")
  echo $(( ${_kfk:-1024} * 5 / 4 + 32 ))
}

# The packages an update looks at: those installed for the running system (except usb-storage when
# the Hub is not on a stick), those asked for (kpkg-wanted: an install, also one that waits for an
# update), and the ones the Hub cannot do without (kpkg_required).
kpkg_wanted() {
  {
    if [ -n "$KPKG_BUILD" ]; then
      for _kw in "$KPKG_DIR/$KPKG_BUILD"/*/PACKAGE; do
        [ -f "$_kw" ] || continue
        _kwn=$(kpkg_field "$_kw" name)
        [ "$_kwn" = usb-storage ] && ! kpkg_stick && continue
        echo "$_kwn"
      done
    fi
    for _kw in $(cat "$KPKG_WANTED_FILE" 2>/dev/null); do
      kpkg_name_ok "$_kw" && echo "$_kw"
    done
    [ -s /cache/kernel6/usb-storage ] && echo usb-storage
    kpkg_adapter_on && echo usb-wifi
    kpkg_bt_on && echo usb-bluetooth
  } | sort -u
}

# kpkg_bt_on: 0 when bt_adapters.json names a Bluetooth adapter besides "default" (as rc.sh)
kpkg_bt_on() {
  grep -o '"id"[[:space:]]*:[[:space:]]*"[a-z0-9]*"' /data/harmony/config/bt_adapters.json 2>/dev/null |
    grep -qv '"default"'
}

kpkg_adapter_on() {
  [ -f /data/harmony/ethernet.conf ] || return 1
  tr -d '\r"' < /data/harmony/ethernet.conf 2>/dev/null | grep -qx 'USB_WIFI_ADAPTER=1'
}

# kpkg_wifi_24_fallback: 0 when an active stored SSID is seen on 2.4 GHz (2412-2484 MHz) in a
# fresh 2.4 GHz-only scan (TYPE=ONLY avoids roaming a 5 GHz Hub) or in the cached scan_results
# table from the last 3 minutes (polls up to 10 s on OK/FAIL-BUSY, single read on FAIL), so
# built-in ath9k can connect after reboot while rc.sh installs usb-wifi
kpkg_wifi_24_fallback() {
  _kwc=/etc/wpa_supplicant.conf
  [ -f "$_kwc" ] || _kwc=/etc/wpa_supplicant.ath0.conf
  [ -f "$_kwc" ] || return 1
  _kw_ssids=$(awk '
    /^[[:space:]]*network[[:space:]]*=[[:space:]]*\{/ { in_net=1; ssid=""; dis=0; next }
    in_net && /^[[:space:]]*\}/ {
      if (ssid != "" && !dis) print ssid
      in_net=0; next
    }
    in_net && /^[[:space:]]*ssid[[:space:]]*=[[:space:]]*"/ {
      s=$0; sub(/^[[:space:]]*ssid[[:space:]]*=[[:space:]]*"/, "", s); sub(/"[[:space:]]*$/, "", s); ssid=s
    }
    in_net && /^[[:space:]]*disabled[[:space:]]*=[[:space:]]*1([[:space:]]|$)/ { dis=1 }
  ' "$_kwc" 2>/dev/null)
  [ -n "$_kw_ssids" ] || return 1
  _kw_match() {
    {
      printf '%s\n' "$_kw_ssids"
      printf '%s\n' "---SCAN---"
      wpa_cli -i ath0 scan_results 2>/dev/null
    } | awk '
      $0 == "---SCAN---" { scan=1; FS="\t"; next }
      !scan { if ($0 != "") want[$0]=1; next }
      scan && NF >= 5 {
        f = $2 + 0
        if (f >= 2412 && f <= 2484 && ($5 in want)) { found=1; exit 0 }
      }
      END { exit (found ? 0 : 1) }
    '
  }
  case "$(wpa_cli -i ath0 scan TYPE=ONLY freq=2412-2484 2>/dev/null)" in
    OK|FAIL-BUSY)
      _kw_t=0
      while [ "$_kw_t" -lt 10 ]; do
        sleep 1
        _kw_t=$((_kw_t + 1))
        _kw_match && return 0
      done
      return 1
      ;;
  esac
  _kw_match
}

# kpkg_want NAME / kpkg_unwant NAME: in kpkg-wanted or out of it
kpkg_want() {
  grep -qx "$1" "$KPKG_WANTED_FILE" 2>/dev/null && return 0
  mkdir -p /cache/kernel6 2>/dev/null
  echo "$1" >> "$KPKG_WANTED_FILE" 2>/dev/null
  return 0
}
kpkg_unwant() {
  [ -f "$KPKG_WANTED_FILE" ] || return 0
  grep -vx "$1" "$KPKG_WANTED_FILE" > "$KPKG_WANTED_FILE.new" 2>/dev/null
  if [ -s "$KPKG_WANTED_FILE.new" ]; then
    mv -f "$KPKG_WANTED_FILE.new" "$KPKG_WANTED_FILE"
  else
    rm -f "$KPKG_WANTED_FILE.new" "$KPKG_WANTED_FILE"
  fi
  return 0
}

# kpkg_manifest_kb FILE: its size in the signed manifest in $TMPDIR, in KB (rounded up); "" unknown
kpkg_manifest_kb() {
  awk -v k="\"$1\"" 'index($0, k) { f = 1 } f && /"size"/ { sub(/.*"size"[: ]*/, ""); sub(/[^0-9].*/, ""); print int(($0 + 1023) / 1024); exit }' \
    "$TMPDIR/manifest.json" 2>/dev/null
}

# kpkg_tmp_ok KB: the download fits in /tmp and in the free RAM (MemAvailable: /tmp may be empty
# and the RAM in use), with 1 MB to spare; a value that cannot be read does not count
kpkg_tmp_ok() {
  for _ktf in $(df -Pk /tmp 2>/dev/null | awk 'NR == 2 { print $4 }') \
              $(awk '$1 == "MemAvailable:" { print $2 }' /proc/meminfo 2>/dev/null); do
    case "$_ktf" in *[!0-9]*) continue ;; esac
    [ "$_ktf" -ge $(( ${1:-0} + 1024 )) ] || return 1
  done
  return 0
}

# kpkg_stick: the data are on a USB stick, so the next boot needs the usb-storage package
kpkg_stick() {
  [ -s /cache/kernel6/usb-storage ]
}

# kpkg_platform: the platform of the release in $TMPDIR (none named: v4)
kpkg_platform() {
  _kpf=$(sed -n 's/.*"platform"[: ]*"\([^"]*\)".*/\1/p' "$TMPDIR/manifest.json" 2>/dev/null | sed -n 1p)
  echo "${_kpf:-v4}"
}

# kpkg_required NAME: 0 when the Hub cannot do without it: usb-storage with the data on a stick
# (init needs it), usb-wifi with the USB Wi-Fi adapter switch on (USB_WIFI_ADAPTER=1). Not
# usb-bluetooth: a USB Bluetooth adapter in use (kpkg_bt_on) does not stop an update.
kpkg_required() {
  case "$1" in
    usb-storage) kpkg_stick ;;
    usb-wifi) kpkg_adapter_on ;;
    *) return 1 ;;
  esac
}

# kpkg_pre_reboot_required NAME: 0 when NAME must be on flash before the restart; usb-wifi can
# wait when an active stored SSID is seen on 2.4 GHz (in a fresh 2.4 GHz scan or in the last
# 3 minutes) so built-in ath9k can connect after reboot while rc.sh installs it.
# Decided once per run (KPKG_WIFI_DEFER) so the required and optional passes never disagree.
KPKG_WIFI_DEFER=""
kpkg_pre_reboot_required() {
  kpkg_required "$1" || return 1
  if [ "$1" = usb-wifi ]; then
    if [ -z "$KPKG_WIFI_DEFER" ]; then
      if kpkg_wifi_24_fallback; then KPKG_WIFI_DEFER=1; else KPKG_WIFI_DEFER=0; fi
    fi
    [ "$KPKG_WIFI_DEFER" = 1 ] && return 1
  fi
  return 0
}

# kpkg_hint: a sentence for a refusal that lacks room: the installed packages nothing uses now
kpkg_hint() {
  [ -n "$KPKG_BUILD" ] || return 0
  _khi=""
  for _khn in "$KPKG_DIR/$KPKG_BUILD"/*/PACKAGE; do
    [ -f "$_khn" ] || continue
    _khn=$(kpkg_field "$_khn" name)
    [ "$_khn" = usb-bluetooth ] && kpkg_bt_on && continue
    kpkg_name_ok "$_khn" && ! kpkg_required "$_khn" && _khi="$_khi $_khn"
  done
  # shellcheck disable=SC2086
  set -- $_khi
  [ $# -gt 0 ] || return 0
  echo " Driver packages you can remove when no device needs them: $* (web UI, or /data/harmony/update.sh kpkg-remove $1)."
}

# kpkg_release_has_build BUILD: the release in $TMPDIR was made with kernel build BUILD
# (kernel6/kbuild-id of its signed manifest: compared by its SHA-256, nothing is downloaded)
kpkg_release_has_build() {
  [ -n "$1" ] && grep -q '"kernel6/kbuild-id"' "$TMPDIR/manifest.json" 2>/dev/null || return 1
  echo "$1" > "$TMPDIR/kbuild-id"
  verify_files "kernel6/kbuild-id=$TMPDIR/kbuild-id" 2>/dev/null
}

# kpkg_stored NAME: 0 when the package of the release in $TMPDIR is on flash: from the same file
# (for whatever build: an update whose kernel write failed stored it), or installed for the
# running system and the release has the same kernel build and platform
kpkg_stored() {
  _kss=$(kpkg_manifest_sha "kernel6/pkg/$1.tar.gz")
  for _ksf in "$KPKG_DIR"/*/"$1"/PACKAGE; do
    [ -f "$_ksf" ] && [ -n "$_kss" ] && [ "$(cat "${_ksf%/PACKAGE}/.sha256" 2>/dev/null)" = "$_kss" ] && return 0
  done
  [ -n "$KPKG_BUILD" ] && [ -f "$KPKG_DIR/$KPKG_BUILD/$1/PACKAGE" ] &&
    [ "$(kpkg_field "$KPKG_DIR/$KPKG_BUILD/$1/PACKAGE" platform)" = "$(kpkg_platform)" ] &&
    kpkg_release_has_build "$KPKG_BUILD"
}

# kpkg_fetch NAME: kernel6/pkg/NAME.tar.gz of the signed manifest in $TMPDIR, downloaded to
# $TMPDIR/kpkg-NAME.tar.gz and checked against the manifest; KF_BUILD, KF_PLATFORM from its PACKAGE
kpkg_fetch() {
  _kf="$TMPDIR/kpkg-$1.tar.gz"
  KF_BUILD=""
  KF_PLATFORM=""
  if ! grep -q "\"kernel6/pkg/$1.tar.gz\"" "$TMPDIR/manifest.json" 2>/dev/null; then
    echo "[-] The release on ${REPO} has no $1 package."
    return 1
  fi
  # into RAM (/tmp) until it is unpacked: only when it fits there
  if ! kpkg_tmp_ok "$(kpkg_manifest_kb "kernel6/pkg/$1.tar.gz")"; then
    echo "[-] Not enough free RAM (/tmp) for the $1 package: restart the Hub and try again."
    return 1
  fi
  if ! download_retry "${REPO}/kernel6/pkg/$1.tar.gz?_=${TIMESTAMP}" "$_kf" 35 3 signed; then
    echo "[-] kernel6/pkg/$1.tar.gz could not be downloaded from ${REPO}."
    return 1
  fi
  if ! verify_files "kernel6/pkg/$1.tar.gz=$_kf"; then
    echo "[-] kernel6/pkg/$1.tar.gz does not match the signed manifest."
    rm -f "$_kf"
    return 1
  fi
  $TAR -xzOf "$_kf" PACKAGE > "$_kf.info" 2>/dev/null
  KF_BUILD=$(kpkg_field "$_kf.info" build)
  KF_PLATFORM=$(kpkg_field "$_kf.info" platform)
  # (the build id names a folder: hex digits only)
  case "$KF_BUILD" in *[!0-9a-f]*) KF_BUILD="" ;; esac
  if [ "$(kpkg_field "$_kf.info" name)" != "$1" ] || [ -z "$KF_BUILD" ]; then
    echo "[-] kernel6/pkg/$1.tar.gz is not the $1 package."
    rm -f "$_kf" "$_kf.info"
    return 1
  fi
  rm -f "$_kf.info"
  return 0
}

# kpkg_unpack TARBALL NAME BUILD SHA: unpacked beside the installed one and renamed over it (a cut
# leaves the old package or the new one, never half of one); its PACKAGE must name NAME and BUILD
kpkg_unpack() {
  kpkg_name_ok "$2" && [ -n "$3" ] || return 1
  _ku="/cache/kernel6/pkg/$3"
  mkdir -p "$_ku" 2>/dev/null || return 1
  rm -rf "${_ku:?}/.${2:?}.new" "${_ku:?}/.${2:?}.old" 2>/dev/null
  if ! mkdir "$_ku/.$2.new" 2>/dev/null || ! $TAR -xzf "$1" -C "$_ku/.$2.new" 2>/dev/null ||
     [ "$(kpkg_field "$_ku/.$2.new/PACKAGE" name)" != "$2" ] ||
     [ "$(kpkg_field "$_ku/.$2.new/PACKAGE" build)" != "$3" ] ||
     ! { echo "$4" > "$_ku/.$2.new/.sha256"; } 2>/dev/null; then
    rm -rf "${_ku:?}/.${2:?}.new" 2>/dev/null
    return 1
  fi
  if [ -d "$_ku/$2" ] && ! mv -f "$_ku/$2" "$_ku/.$2.old" 2>/dev/null; then
    rm -rf "${_ku:?}/.${2:?}.new" 2>/dev/null
    return 1
  fi
  if ! mv -f "$_ku/.$2.new" "$_ku/$2" 2>/dev/null; then
    [ -d "$_ku/.$2.old" ] && mv -f "$_ku/.$2.old" "$_ku/$2" 2>/dev/null
    rm -rf "${_ku:?}/.${2:?}.new" 2>/dev/null
    return 1
  fi
  rm -rf "${_ku:?}/.${2:?}.old" 2>/dev/null
  return 0
}

# kpkg_plan required|optional: of the packages this Hub uses (kpkg_wanted), those it cannot do
# without or the others, that the release in $TMPDIR has and that are not on flash yet: KPKG_NEW,
# the names, and KPKG_KB, the room they need. Left out: a package the release does not have (its
# root file system has the drivers).
kpkg_plan() {
  KPKG_NEW=""
  KPKG_KB=0
  for _n in $(kpkg_wanted); do
    grep -q "\"kernel6/pkg/$_n.tar.gz\"" "$TMPDIR/manifest.json" 2>/dev/null || continue
    kpkg_stored "$_n" && continue
    if kpkg_pre_reboot_required "$_n"; then _kpr=required; else _kpr=optional; fi
    [ "$_kpr" = "$1" ] || continue
    KPKG_NEW="$KPKG_NEW $_n"
    KPKG_KB=$((KPKG_KB + $(kpkg_flash_kb "$_n")))
  done
  return 0
}

# kpkg_drop BUILD NAME: one package off the flash, and its build's folder when it was the last
kpkg_drop() {
  case "$1" in ''|*[!0-9a-f]*) return 1 ;; esac
  kpkg_name_ok "$2" || return 1
  rm -rf "/cache/kernel6/pkg/${1:?}/${2:?}" "/cache/kernel6/pkg/${1:?}/.${2:?}.new" \
         "/cache/kernel6/pkg/${1:?}/.${2:?}.old" 2>/dev/null
  rmdir "/cache/kernel6/pkg/${1:?}" 2>/dev/null
  return 0
}

# kpkg_get PLATFORM: fetches and stores the packages of KPKG_NEW, one after the other (one in RAM
# at a time), in /cache/kernel6/pkg/<their build>, beside the running system's. Every one must be
# of the release's platform and of its kernel build. KPKG_STORED: "<build>/<name>" of those this
# run stored that were not there before. 1 at the first that fails (KPKG_FAILED: its name;
# KPKG_WHY: fetch or store): what this run stored goes again, and nothing else.
kpkg_get() {
  KPKG_FAILED=""
  KPKG_WHY=""
  _kgb=""
  for _n in $KPKG_NEW; do
    echo "[*] Kernel module package $_n..."
    KPKG_WHY=fetch
    if ! kpkg_fetch "$_n"; then
      KPKG_FAILED="$_n"
      break
    fi
    if [ "$KF_PLATFORM" != "$1" ] || { [ -n "$_kgb" ] && [ "$KF_BUILD" != "$_kgb" ]; } ||
       { grep -q '"kernel6/kbuild-id"' "$TMPDIR/manifest.json" && ! kpkg_release_has_build "$KF_BUILD"; }; then
      echo "[-] kernel6/pkg/$_n.tar.gz is for another system (build $KF_BUILD, platform $KF_PLATFORM)."
      rm -f "$TMPDIR/kpkg-$_n.tar.gz"
      KPKG_FAILED="$_n"
      break
    fi
    _kgb="$KF_BUILD"
    KPKG_WHY=store
    _kgh=0
    [ -d "$KPKG_DIR/$KF_BUILD/$_n" ] && _kgh=1
    if ! kpkg_unpack "$TMPDIR/kpkg-$_n.tar.gz" "$_n" "$KF_BUILD" "$(kpkg_manifest_sha "kernel6/pkg/$_n.tar.gz")"; then
      rm -f "$TMPDIR/kpkg-$_n.tar.gz"
      KPKG_FAILED="$_n"
      break
    fi
    rm -f "$TMPDIR/kpkg-$_n.tar.gz"
    [ $_kgh = 1 ] || KPKG_STORED="$KPKG_STORED $KF_BUILD/$_n"
    echo "[+] Kernel module package $_n stored (build $KF_BUILD)."
  done
  KPKG_KB=0
  [ -n "$KPKG_FAILED" ] || return 0
  for _kgs in $KPKG_STORED; do
    kpkg_drop "${_kgs%/*}" "${_kgs#*/}"
  done
  KPKG_STORED=""
  return 1
}

# The "[-]" line for a package the Hub cannot do without that kpkg_get could not get
kpkg_get_failed() {
  _kgw="could not be fetched"
  [ "$KPKG_WHY" = store ] && _kgw="could not be stored on flash"
  if [ "$KPKG_FAILED" = usb-storage ]; then
    echo "[-] The Hub's data are on a USB stick, which the new system reaches only with its usb-storage package, and that package ${_kgw}. Nothing was changed: run the update again."
  else
    echo "[-] The Hub uses the ${KPKG_FAILED} package, and the new system's ${_kgw}. Nothing was changed: run the update again."
  fi
}

# kpkg_bring_optional PLATFORM: the packages the Hub can do without (installed, or asked for), one by one
# and only with room for them. One that cannot come never stops an update: it can be installed
# again in the new system.
kpkg_bring_optional() {
  kpkg_plan optional
  for _kbn in $KPKG_NEW; do
    KPKG_NEW="$_kbn"
    _kbk=$(( $(kpkg_flash_kb "$_kbn") + $(flash_reserve_kb) ))
    _kbf=$(flash_free_kb /cache/kernel6)
    case "$_kbf" in
      ''|*[!0-9]*) ;;
      *)
        if [ "$_kbf" -lt "$_kbk" ]; then
          if [ "$_kbn" = usb-wifi ] && kpkg_required "$_kbn"; then
            echo "[!] No room for the $_kbn package of the new system (${_kbk} KB needed, ${_kbf} KB free). The Hub will use built-in 2.4 GHz Wi-Fi after the restart while rc.sh installs it (the adapter is used at the following restart)."
          elif [ "$_kbn" = usb-bluetooth ] && kpkg_bt_on; then
            echo "[!] No room for the $_kbn package of the new system (${_kbk} KB needed, ${_kbf} KB free). The USB Bluetooth adapter does not work until it is installed and the Hub restarted: the Hub tries to install it after the restart."
          else
            echo "[!] No room for the $_kbn package of the new system (${_kbk} KB needed, ${_kbf} KB free). Nothing uses it now: install it again after the update if you need it."
          fi
          continue
        fi ;;
    esac
    # what one failed must not take along the ones stored before it
    KPKG_STORED=""
    # (its "[-]" lines as "[!]": the first "[-]" of the log is shown as an update's error)
    kpkg_get "$1" > "$TMPDIR/kpkg-get.log" 2>&1
    _kbr=$?
    sed 's/^\[-\]/[!]/' "$TMPDIR/kpkg-get.log" 2>/dev/null
    rm -f "$TMPDIR/kpkg-get.log"
    if [ $_kbr != 0 ]; then
      if [ "$_kbn" = usb-wifi ] && kpkg_required "$_kbn"; then
        echo "[!] The new system will use built-in 2.4 GHz Wi-Fi after the restart while rc.sh installs $_kbn (the adapter is used at the following restart)."
      elif [ "$_kbn" = usb-bluetooth ] && kpkg_bt_on; then
        echo "[!] The new system comes without the $_kbn package. The USB Bluetooth adapter does not work until it is installed and the Hub restarted: the Hub tries to install it after the restart."
      else
        echo "[!] The new system comes without the $_kbn package. Nothing uses it now: install it again after the update if you need it."
      fi
    fi
  done
  KPKG_NEW=""
  KPKG_KB=0
  return 0
}

# kpkg_prune: packages of other kernel builds that nothing needs (an earlier update whose kernel
# write failed), except those of the release in $TMPDIR. Not while a root file system waits for
# the next boot: they may be its own. Not in the fallback boot either: the running build is not
# known there. (rc.sh does the same at every boot.)
kpkg_prune() {
  [ ! -e /cache/kernel6/rootfs.sqfs ] && grep -q '^overlay / overlay' /proc/mounts 2>/dev/null || return 0
  for _kpp in "$KPKG_DIR"/*/*/PACKAGE; do
    [ -f "$_kpp" ] || continue
    _kpp="${_kpp%/PACKAGE}"
    _kpn="${_kpp##*/}"
    _kpb="${_kpp%/*}"
    _kpb="${_kpb##*/}"
    [ "$_kpb" = "$KPKG_BUILD" ] && continue
    _kps=$(kpkg_manifest_sha "kernel6/pkg/$_kpn.tar.gz")
    [ -n "$_kps" ] && [ "$(cat "$_kpp/.sha256" 2>/dev/null)" = "$_kps" ] && continue
    kpkg_drop "$_kpb" "$_kpn"
  done
  return 0
}

# kpkg_sources: where the release of this system, or of the staged one, can be: the source in use,
# the one of the last check, and the official branches of both channels and both platforms (an
# apply moves between them: pick_official_branch, follow_time64; the rewrite to the running
# platform's branches above does not hold here). The signed manifest decides which one is right.
kpkg_sources() {
  {
    echo "$REPO"
    _kcs=$(sed -n 's/^source=//p' /data/harmony/update_state.conf 2>/dev/null | tr -d '\r\n ')
    [ -z "$_kcs" ] || ! repo_ok "$_kcs" || echo "$_kcs"
    if [ "$UPDATE_CHANNEL" = beta ]; then
      printf '%s\n' "$OTA_T64_BETA" "$OTA_V4_BETA" "$OTA_T64_STABLE" "$OTA_V4_STABLE"
    else
      printf '%s\n' "$OTA_T64_STABLE" "$OTA_V4_STABLE" "$OTA_T64_BETA" "$OTA_V4_BETA"
    fi
  } | awk '!s[$0]++'
}

# kpkg_followed SOURCE: an update of this Hub would look there (kpkg_find; _kfr: the source in use)
kpkg_followed() {
  [ "$1" = "$_kfr" ] && return 0
  [ "$DEV_CHANNEL" = 1 ] && return 1
  case "$_kfr" in "$OTA_STABLE"|"$OTA_BETA") ;; *) return 1 ;; esac
  case "$1" in
    "$OTA_V4_STABLE"|"$OTA_T64_STABLE") return 0 ;;
    "$OTA_V4_BETA"|"$OTA_T64_BETA") [ "$UPDATE_CHANNEL" = beta ] ;;
    *) return 1 ;;
  esac
}

# kpkg_find root|build: REPO becomes the first of kpkg_sources whose signed manifest (left in
# $TMPDIR) holds the staged root file system, or the kernel build and platform of the running one.
# 1 when none does (REPO as before); KPKG_SEEN=1 when a manifest was read at all, KPKG_NEWER=1
# when a source an update follows holds a newer version than this Hub runs. The token of a private
# source goes to that source only.
kpkg_find() {
  _kfr="$REPO"
  _kft="$TOKEN_ARG"
  KPKG_SEEN=0
  KPKG_NEWER=0
  _kfo=$(get_local_version)
  for _kfs in $(kpkg_sources); do
    REPO="$_kfs"
    TOKEN_ARG=""
    _kfn=1
    if [ "$_kfs" = "$_kfr" ]; then
      TOKEN_ARG="$_kft"
      _kfn=3
    fi
    _kfv=$(fetch_signed_manifest "$TMPDIR" "" "$_kfn" 2>/dev/null) || continue
    KPKG_SEEN=1
    if [ "$1" = root ]; then
      verify_files "kernel6/harmony-hub-rootfs.sqfs=/cache/kernel6/rootfs.sqfs" 2>/dev/null && return 0
    else
      [ "$(kpkg_platform)" = "$ROM_PLATFORM" ] && kpkg_release_has_build "$KPKG_BUILD" && return 0
      kpkg_followed "$_kfs" && is_version_newer "$_kfv" "$_kfo" && KPKG_NEWER=1
    fi
  done
  REPO="$_kfr"
  TOKEN_ARG="$_kft"
  return 1
}

# kpkg_room: 0 when the packages of KPKG_NEW (KPKG_KB) fit on flash with the reserve, else the
# refusal. A free space that cannot be read is not checked.
kpkg_room() {
  [ -n "$KPKG_NEW" ] || return 0
  _need=$((KPKG_KB + $(flash_reserve_kb)))
  _free=$(flash_free_kb /cache/kernel6)
  case "$_free" in
    ''|*[!0-9]*) echo "[!] Free space on flash unknown: not checked."; return 0 ;;
  esac
  [ "$_free" -ge "$_need" ] && return 0
  _big=$(room_hint "")
  echo "[-] Kernel module packages (${KPKG_NEW# }): about ${_need} KB needed on flash and ${_free} KB are free. Nothing was changed: free at least $((_need - _free)) KB${_big:+ (largest you can remove: $_big)} and try again.$(kpkg_hint)"
  return 1
}

# The staged root file system has its packages (apply_kernel6, kpkg-sync): its MD5, which kpkg-sync
# compares before it fetches anything
kpkg_mark_synced() {
  [ -f /cache/kernel6/rootfs.sqfs ] || return 0
  { file_md5 /cache/kernel6/rootfs.sqfs > /cache/kernel6/rootfs.sqfs.kpkg; } 2>/dev/null
  return 0
}

# kpkg_lock WAIT: the apply lock (one update.sh that changes the installation at a time); waits up
# to WAIT seconds for a running owner (kpkg-sync: the apply that started safe_reboot.sh is ending)
KPKG_LOCKED=0
kpkg_lock() {
  _kl=0
  while ! mkdir "$APPLY_LOCK" 2>/dev/null; do
    if ! apply_lock_owner_runs; then
      rm -rf /tmp/ota_update.lock 2>/dev/null
      mkdir "$APPLY_LOCK" 2>/dev/null && break
    fi
    if [ $_kl -ge "$1" ]; then
      echo "[-] A software update is running: try again when it has ended."
      return 1
    fi
    sleep 1
    _kl=$((_kl + 1))
  done
  echo "$$" > "$APPLY_LOCK/pid"
  proc_start $$ > "$APPLY_LOCK/start"
  KPKG_LOCKED=1
  # the download of a run that was killed (RAM): with the lock ours, nobody uses it
  rm -rf /tmp/kpkg.* 2>/dev/null
  return 0
}
kpkg_end() {
  case "$TMPDIR" in /tmp/kpkg.*) rm -rf "$TMPDIR" 2>/dev/null ;; esac
  [ "$KPKG_LOCKED" = 1 ] && rm -rf /tmp/ota_update.lock 2>/dev/null
  KPKG_LOCKED=0
  return "$1"
}

do_kpkg_install() {
  _n="$1"
  if ! kpkg_name_ok "$_n"; then
    echo "[-] Bad package name: ${_n}"
    return 1
  fi
  if [ -z "$KPKG_BUILD" ]; then
    echo "[-] This system has no kernel module packages (its root file system has every driver)."
    return 1
  fi
  if ! grep -q "^$_n " "$KPKG_INDEX" 2>/dev/null; then
    echo "[-] There is no $_n package for this system."
    return 1
  fi
  kpkg_want "$_n"
  if [ -f "$KPKG_DIR/$KPKG_BUILD/$_n/PACKAGE" ]; then
    echo "[+] The $_n package is installed."
    return 0
  fi
  kpkg_lock 0 || return 1
  TMPDIR="/tmp/kpkg.$$"
  mkdir -p "$TMPDIR" || { kpkg_end 1; return 1; }
  echo "[*] Looking for the release of this system (kernel build $KPKG_BUILD)..."
  if ! kpkg_find build; then
    if [ $KPKG_NEWER = 1 ]; then
      echo "[-] update_required: the update source holds a newer system than this Hub runs. Update the Hub: the update installs the $_n package with it."
      kpkg_end 4
      return 4
    fi
    if [ $KPKG_SEEN = 1 ]; then
      echo "[-] No update source holds the release of the system this Hub runs (kernel build $KPKG_BUILD), and none a newer one: the $_n package cannot be fetched. tools/install_kernel6.py installs a system with its packages from a PC."
    else
      echo "[-] No signed release manifest could be read from ${REPO}: check the Hub's internet connection and try again."
    fi
    kpkg_end 1
    return 1
  fi
  if ! grep -q "\"kernel6/pkg/$_n.tar.gz\"" "$TMPDIR/manifest.json" 2>/dev/null; then
    echo "[-] The release on ${REPO} has no $_n package."
    kpkg_end 1
    return 1
  fi
  KPKG_NEW="$_n"
  KPKG_KB=$(kpkg_flash_kb "$_n")
  kpkg_room || { kpkg_end 1; return 1; }
  if ! kpkg_get "$ROM_PLATFORM"; then
    [ "$KPKG_WHY" = store ] && echo "[-] The $_n package could not be stored in $KPKG_DIR (flash full?). Nothing was changed."
    kpkg_end 1
    return 1
  fi
  rm -f /cache/kernel6/usb-pkg-missing 2>/dev/null
  /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true
  echo "[+] Installed the $_n package (build $KPKG_BUILD)."
  [ "$_n" = usb-wifi ] && echo "[*] A USB Wi-Fi adapter is taken at the next restart."
  [ "$_n" = usb-bluetooth ] && echo "[*] A USB Bluetooth adapter is taken at the next restart."
  kpkg_end 0
}

do_kpkg_remove() {
  _n="$1"
  if ! kpkg_name_ok "$_n"; then
    echo "[-] Bad package name: ${_n}"
    return 1
  fi
  if [ -z "$KPKG_BUILD" ] || [ ! -d "$KPKG_DIR/$KPKG_BUILD/$_n" ]; then
    kpkg_unwant "$_n"
    echo "[+] The $_n package is not installed."
    return 0
  fi
  if [ "$_n" = usb-storage ] && kpkg_stick; then
    echo "[-] The Hub's data are on a USB stick, which it reaches only with the $_n package: move them back to the flash first."
    return 1
  fi
  if [ "$_n" = usb-wifi ] && kpkg_adapter_on; then
    echo "[-] The USB Wi-Fi adapter switch is on: turn it off first."
    return 1
  fi
  if [ "$_n" = usb-bluetooth ] && kpkg_bt_on; then
    echo "[-] A USB Bluetooth adapter is set up (bt_adapters.json): remove it there first."
    return 1
  fi
  # a driver of it in use (an adapter, a stick): its file stays open in the kernel until rmmod
  for _m in $(awk -v n="$_n" '$1 == n { print $2 }' "$KPKG_INDEX" 2>/dev/null); do
    _mn=$(basename "$_m" .ko | tr - _)
    if grep -q "^$_mn " /proc/modules 2>/dev/null; then
      echo "[-] The $_n package is in use ($_mn is loaded): restart the Hub without the device, then remove it."
      return 1
    fi
  done
  kpkg_lock 0 || return 1
  kpkg_drop "$KPKG_BUILD" "$_n"
  kpkg_unwant "$_n"
  echo "[+] Removed the $_n package."
  kpkg_end 0
}

do_kpkg_sync() {
  [ -f /cache/kernel6/rootfs.sqfs ] || return 0
  _want=$(kpkg_wanted)
  [ -n "$_want" ] || return 0
  _md5=$(file_md5 /cache/kernel6/rootfs.sqfs)
  [ -n "$_md5" ] && [ "$(cat /cache/kernel6/rootfs.sqfs.kpkg 2>/dev/null)" = "$_md5" ] && return 0
  kpkg_lock 30 || return 1
  TMPDIR="/tmp/kpkg.$$"
  mkdir -p "$TMPDIR" || { kpkg_end 1; return 1; }
  # shellcheck disable=SC2086
  echo "[*] Kernel module packages for the system staged for the next boot:" $_want
  if ! kpkg_find root; then
    if [ $KPKG_SEEN = 1 ]; then
      echo "[-] The staged root file system is not the one of a release on an update source: its packages are not known."
    else
      echo "[-] No signed release manifest could be read from ${REPO}: check the Hub's internet connection."
    fi
    kpkg_end 1
    return 1
  fi
  _pf=$(kpkg_platform)
  kpkg_plan required
  kpkg_room || { kpkg_end 1; return 1; }
  if ! kpkg_get "$_pf"; then
    kpkg_get_failed
    kpkg_end 1
    return 1
  fi
  kpkg_bring_optional "$_pf"
  kpkg_mark_synced
  /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true
  kpkg_end 0
}

do_kpkg_status() {
  echo "build=${KPKG_BUILD}"
  [ -n "$KPKG_BUILD" ] || return 0
  for _n in $(cut -d' ' -f1 "$KPKG_INDEX" 2>/dev/null | sort -u); do
    if [ -f "$KPKG_DIR/$KPKG_BUILD/$_n/PACKAGE" ]; then echo "$_n installed"; else echo "$_n available"; fi
  done
}

pick_official_branch
case "$CMD" in check|apply) follow_time64 ;; esac

case "$CMD" in
  check)
    do_check
    ;;
  apply)
    apply_locked
    ;;
  fetch-remote|fetch-remote-ota)
    do_fetch_remote_ota
    ;;
  repair-tls)
    # not while an update runs (it installs these files itself); a lock left by a killed run is
    # taken over as apply_locked does
    if ! mkdir "$APPLY_LOCK" 2>/dev/null; then
      if apply_lock_owner_runs; then
        echo "[-] A software update is running: TLS files not repaired now."
        exit 1
      fi
      rm -rf "$APPLY_LOCK" 2>/dev/null
      if ! mkdir "$APPLY_LOCK" 2>/dev/null; then
        echo "[-] A software update is starting: TLS files not repaired now."
        exit 1
      fi
    fi
    echo "$$" > "$APPLY_LOCK/pid"
    proc_start $$ > "$APPLY_LOCK/start"
    do_repair_tls
    _rc=$?
    rm -rf "$APPLY_LOCK" 2>/dev/null
    exit $_rc
    ;;
  elite|remote)
    do_remote_ota "$SLOT_ARG"
    ;;
  cleanup)
    cleanup_stale
    ;;
  dev-list)
    do_dev_list
    ;;
  kpkg-install)
    do_kpkg_install "$KPKG_ARG"
    ;;
  kpkg-remove)
    do_kpkg_remove "$KPKG_ARG"
    ;;
  kpkg-sync)
    do_kpkg_sync
    ;;
  kpkg-status)
    do_kpkg_status
    ;;
  status)
    if [ -f /data/harmony/update_state.conf ]; then
      cat /data/harmony/update_state.conf
    else
      echo "No update check performed yet."
    fi
    ;;
  *)
    apply_locked
    ;;
esac

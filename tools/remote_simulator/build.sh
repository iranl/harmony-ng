#!/bin/bash
set -euo pipefail
mkdir -p /tmp/tree/{payload,tools,remote,build/vendor}
cd /tmp/tree
cp /src/LICENSE .
cp -r /src/source payload/
cp -r /src/remote_render tools/
cp -r /src/themes remote/
cp -r /src/theme-sources build/vendor/
chmod +x tools/remote_render/build.sh
export TZ=UTC
mkdir -p /out/data
if [[ "${USE_THEME_CACHE:-}" = "1" && -d /theme-cache ]]; then
  rm -rf /out/data/themes
  cp -r /theme-cache /out/data/themes
  tools/remote_render/build.sh
else
  python3 tools/remote_render/build_theme.py -o /out/data/themes
fi
cp /sim/fixture.json /out/data/remote_rf_config.json
if [[ -f /sim/fixture-theatre.json ]]; then
  cp /sim/fixture-theatre.json /out/data/fixture-theatre.json
fi
build/tmp/remote-render/remote_render render --root /out --theme dark --layout list --font-size large --time 15:30 --battery 82 -o /out/reference.png
R=payload/source/remote
H=tools/remote_render
flags=(-O2 -Wall -Wno-unused-function -Ipayload/source -I"$R" -I"$H" -I"$H/wasm_compat" -I/sim/compat)
motion=()
if ! printf '#include "remote_transition.h"\nvoid probe(void){ transition_tick(); }\n' |
    emcc "${flags[@]}" -Werror=implicit-function-declaration -x c -fsyntax-only - >/dev/null 2>&1; then
    flags+=(-DSIM_BLOCKING_TRANSITIONS)
    motion=(-Dtransition_play=sim_run_motion -Dfb_present=sim_collect -Dget_monotonic_ms=sim_motion_ms)
fi
if grep -q 'bool transition_drag(' "$R/remote_transition.h"; then
    flags+=(-DSIM_PAGE_DRAG)
fi
if grep -q 'bool transition_track_swipe(' "$R/remote_transition.h"; then
    flags+=(-DSIM_TRACK_SWIPE)
fi
if grep -q 'badge_x' "$R/remote_ui.h"; then
    flags+=(-DSIM_HDR_BADGE)
fi
if grep -q 'pair_opt_y(' "$R/remote_ui.h"; then
    flags+=(-DSIM_PAIR_OPT_Y)
fi
if grep -q 'ui_netpair_active(' "$R/remote_ui.h"; then
    flags+=(-DSIM_HAS_NETPAIR)
fi
if grep -q 'ui_btpair_active(' "$R/remote_ui.h"; then
    flags+=(-DSIM_HAS_BTPAIR)
fi
if grep -q 'pairable' "$R/remote_state.h"; then
    flags+=(-DSIM_HAS_PAIRABLE)
fi
if grep -q 'settings_item_at(int x' "$R/remote_ui.h"; then
    flags+=(-DSIM_SETTINGS_ITEM_XY)
fi
if grep -q 'y >= UI_CONTENT_Y && y < SETTINGS_LIST_Y' "$R/remote_input.c"; then
    flags+=(-DSIM_HEADING_BACK)
fi
emcc "${flags[@]}" "${motion[@]}" -c "$R/remote_transition.c" -o motion.o
emcc "${flags[@]}" -Dclock_gettime=sim_clock_gettime -c "$R/remote_state.c" -o state.o
emcc "${flags[@]}" -Dopen=sim_no_device -c "$R/remote_input.c" -o input.o
# Keep only the outbound report encoders. Other operations use host callbacks.
rf=(-Dwrite=sim_rf_write -Dopen=sim_no_device -ffunction-sections)
for fn in build_combined_activity_sequence rf_send_{help_request,help_answer,fix_request,sleep_request,pair_input,bt_pair_request,full_sync_request,sync_query} rf_{query_device_info,start_pairing,stop_pairing,unpair} send_{remote_config_backup,version_report}_rf; do
    rf+=("-D$fn=unused_$fn")
done
emcc "${flags[@]}" "${rf[@]}" -c "$R/remote_rf.c" -o rf.o
sources=(motion.o "$R"/remote_{fb,config,ui,ui_activities,ui_devices,ui_numpad,ui_favorites,ui_gestures,ui_settings,nav,ui_pairing,ui_menu,ui_help,ui_sleep,ui_activity,link,rf_ota,i18n,theme,ui_scroll}.c
         payload/source/{remote_stock_icons,sha256,cJSON}.c "$H/render_state.c" /sim/host.c state.o input.o rf.o)
for src in "$R"/remote_{ui_netpair,layouts,ui_btpair,ui_steps,ui_fixes}.c; do
    if [[ -f "$src" ]]; then sources+=("$src"); fi
done
# Remote plugins (themes and apps): remote_input.c, remote_rf.c and the Settings actions call them
for src in "$R"/remote_plugin{,_app,_view}.c payload/source/remote_plugin_pkg.c; do
    if [[ -f "$src" ]]; then sources+=("$src"); fi
done
# 4.1.1 moved Back into the Settings actions unit. Keep its navigation and
# visual preferences, but route all requests through the host allowlist.
settings=()
if grep -q 'settings_open_theme_picker(' "$R/remote_ui.h"; then
    flags+=(-DSIM_THEME_PICKER)
    settings=(-Dexecute_settings_action=sim_apply_setting -Dsave_settings_conf=sim_no_save)
    emcc "${flags[@]}" "${settings[@]}" -Dtime=sim_time -c "$R/remote_ui_settings_actions.c" -o settings.o
    sources+=(settings.o)
fi
if grep -q 'ui_settings_caller(' "$R/remote_ui.h"; then
    flags+=(-DSIM_SETTINGS_CALLER)
fi
options=(-sMODULARIZE=1 -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=524288 -sEXPORTED_RUNTIME_METHODS=ccall,FS,HEAPU8 -sEXPORTED_FUNCTIONS=_main,_malloc,_free -sSINGLE_FILE=1)
emcc --version > /out/compiler.txt
printf '%s\n' "${flags[@]}" 'remote_transition.c:' "${motion[@]}" 'remote_state.c: -Dclock_gettime=sim_clock_gettime' 'remote_input.c: -Dopen=sim_no_device' 'remote_rf.c:' "${rf[@]}" 'settings:' "${settings[@]}" '-Dtime=sim_time' "${sources[@]}" "${options[@]}" > /out/flags.txt
emcc "${flags[@]}" -Dtime=sim_time "${sources[@]}" "${options[@]}" -o /out/firmware.js

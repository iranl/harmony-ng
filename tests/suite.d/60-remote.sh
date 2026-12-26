# Remote power, watchdog and shell scripts; remote UI screens and state

. "$SCRIPT_DIR/remote_test_srcs.sh"

# Suspend gates, the reboot decision after leaving the cradle and per power source, the last look before a suspend,
# SIGUSR2 and a clock step (power thread on the mock; no helper, exec or clock change on the host)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_power_paths" \
    "$SCRIPT_DIR/test_remote_power_paths.c" "${REMOTE_TEST_SRCS[@]}" \
    -Wl,--wrap=system,--wrap=execv,--wrap=settimeofday,--wrap=time -ldl -lpthread -lm
POWER_PATHS_DIR="$(mktemp -d /tmp/hng_power_paths.XXXXXX)"
HARMONY_MOCK_DIR="$POWER_PATHS_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_power_paths"
rm -rf "$POWER_PATHS_DIR"

# The step of a running switch and the single fixes of Help: hub_rf's senders and the remote's screens
# in one program, with the frames between them, lost ones and a silent or older Hub
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_steps" \
    "$SCRIPT_DIR/test_remote_steps.c" "$SCRIPT_DIR/rf_hub_side.c" "${REMOTE_TEST_SRCS[@]}" \
    -Wl,--wrap=get_monotonic_ms,--wrap=ui_label,--wrap=ui_progress -lpthread -lm
STEPS_DIR="$(mktemp -d /tmp/hng_remote_steps.XXXXXX)"
HARMONY_MOCK_DIR="$STEPS_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" timeout 60 "$BUILD_DIR/test_remote_steps" \
    || { rm -rf "$STEPS_DIR"; exit 1; }
rm -rf "$STEPS_DIR"

# The crash handler in remote_main.c uses async-signal-safe calls only
CRASH_SRCS=()
for f in "$REPO_ROOT"/payload/source/remote/*.c; do
    [ "${f##*/}" = "remote_main.c" ] || CRASH_SRCS+=("$f")
done
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_crash_handler" \
    "$SCRIPT_DIR/test_remote_crash_handler.c" "${CRASH_SRCS[@]}" \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,mfg_id,cJSON,sha256,timezone_db,remote_plugin_pkg}.c \
    -Wl,--wrap=fopen,--wrap=localtime,--wrap=system -lpthread -lm
CRASH_DIR="$(mktemp -d /tmp/hng_crash.XXXXXX)"
HARMONY_MOCK_DIR="$CRASH_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_crash_handler"
rm -rf "$CRASH_DIR"

# Settings, Hub config and usage files: a write cut short keeps the old file; settings range checks
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_settings_files" \
    "$SCRIPT_DIR/test_remote_settings_files.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
SETTINGS_FILES_DIR="$(mktemp -d /tmp/hng_settings_files.XXXXXX)"
HARMONY_MOCK_DIR="$SETTINGS_FILES_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_settings_files"
rm -rf "$SETTINGS_FILES_DIR"

# Streamed config push on the remote: frames taken only in order, none outside a push
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_stream_rx" \
    "$SCRIPT_DIR/test_remote_stream_rx.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
STREAM_RX_DIR="$(mktemp -d /tmp/hng_stream_rx.XXXXXX)"
HARMONY_MOCK_DIR="$STREAM_RX_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_stream_rx"
rm -rf "$STREAM_RX_DIR"

# Every device command name the Hub can push is kept (3 devices x 200 through push, save, load)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_config_limits" \
    "$SCRIPT_DIR/test_remote_config_limits.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
CONFIG_LIMITS_DIR="$(mktemp -d /tmp/hng_config_limits.XXXXXX)"
HARMONY_MOCK_DIR="$CONFIG_LIMITS_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_config_limits"
rm -rf "$CONFIG_LIMITS_DIR"

# Theme font length check with the remote's 32-bit long (remote_theme.c compiled into the test)
THEME_FONT_SRCS=()
for f in "${REMOTE_TEST_SRCS[@]}"; do
    [ "${f##*/}" = "remote_theme.c" ] || THEME_FONT_SRCS+=("$f")
done
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_theme_font" \
    "$SCRIPT_DIR/test_remote_theme_font.c" "${THEME_FONT_SRCS[@]}" -lpthread -lm
"$BUILD_DIR/test_remote_theme_font"

# Textured activities use synthetic PNGs to check alpha blending, state and icon placement.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_textured_grid" \
    "$SCRIPT_DIR/test_remote_textured_grid.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
"$BUILD_DIR/test_remote_textured_grid"

# A wide logo cropped to its ink scales from its own rows (transparent side margins, fast and slow scaler)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_logo_crop" \
    "$SCRIPT_DIR/test_remote_logo_crop.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
"$BUILD_DIR/test_remote_logo_crop"

# The Vibration setting: a pulse on the capacitive keys and command buttons, none on menus, swipes and hard keys
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_haptic" \
    "$SCRIPT_DIR/test_remote_haptic.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
HAPTIC_DIR="$(mktemp -d /tmp/hng_haptic.XXXXXX)"
HARMONY_MOCK_DIR="$HAPTIC_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_haptic"
rm -rf "$HAPTIC_DIR"

# Settings pages: texts fit beside values and badges in every language, taps hit the drawn rows,
# leaving the Suspend page returns to its own Power item, no navigation key switch, the Select key prompt fits,
# the Restart remote page follows the power source
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_settings_screens" \
    "$SCRIPT_DIR/test_remote_settings_screens.c" "${REMOTE_TEST_SRCS[@]}" \
    -Wl,--wrap=fb_draw_text_aa,--wrap=ui_row,--wrap=ui_key,--wrap=execute_settings_action,--wrap=blit_png_file -lpthread -lm
SETTINGS_SCREENS_DIR="$(mktemp -d /tmp/hng_settings_screens.XXXXXX)"
HARMONY_MOCK_DIR="$SETTINGS_SCREENS_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_settings_screens"
rm -rf "$SETTINGS_SCREENS_DIR"

# The main loop's OTA timeout against the RF thread's handlers; one pairing worker after stop + start
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_shared_state" \
    "$SCRIPT_DIR/test_remote_shared_state.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
SHARED_STATE_DIR="$(mktemp -d /tmp/hng_shared_state.XXXXXX)"
HARMONY_MOCK_DIR="$SHARED_STATE_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_shared_state"
rm -rf "$SHARED_STATE_DIR"

# RF visual improvements: font scaling, top nav dots, float-left widths, numpad enable, favorites grid, 32 devices, per-key confirm
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_visual_improvements" \
    "$SCRIPT_DIR/test_remote_visual_improvements.c" "${REMOTE_TEST_SRCS[@]}" \
    -Wl,--wrap=blit_png_file,--wrap=blit_png_file_faded,--wrap=blit_png_logo,--wrap=ui_label -lpthread -lm
VIS_DIR="$(mktemp -d /tmp/hng_remote_vis.XXXXXX)"
mkdir -p "$VIS_DIR/data/assets/custom"
cp "$REPO_ROOT/tests/fixtures/tile_icon.png" "$VIS_DIR/data/assets/custom/32769.png"
HARMONY_MOCK_DIR="$VIS_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_visual_improvements"
rm -rf "$VIS_DIR"

# remote_ui's log in RAM: no line per sync query by default, rotation past the limit
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_log" \
    "$SCRIPT_DIR/test_remote_log.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
"$BUILD_DIR/test_remote_log"

# Long-lived fds of remote_ui, hub_daemon and hub_rf are close-on-exec
python3 "$SCRIPT_DIR/test_fd_cloexec.py"

# UTF-8/Hebrew rendering, RF round trips and mirrored button geometry (test_remote_hebrew.c,
# test_remote_hebrew_sync.c, test_remote_hebrew_labels.c).
for hebrew_test in hebrew hebrew_sync hebrew_labels; do
    hebrew_flags=()
    if [ "$hebrew_test" = hebrew_labels ]; then
        hebrew_flags=(-Wl,--wrap=fb_draw_text_aa,--wrap=resolve_button_icon,--wrap=blit_png_file)
    fi
    build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
        -o "$BUILD_DIR/test_remote_$hebrew_test" "$SCRIPT_DIR/test_remote_$hebrew_test.c" \
        "${REMOTE_TEST_SRCS[@]}" "${hebrew_flags[@]}" -lpthread -lm
    HEBREW_DIR=$(mktemp -d)
    HARMONY_MOCK_DIR="$HEBREW_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_$hebrew_test"
    rm -rf "$HEBREW_DIR"
done

# USB-only bidi/font support, missing/corrupt assets, bounded fallback and OTA exclusion
# (builds test_remote_text_external.c).
python3 "$SCRIPT_DIR/test_remote_text_usb.py"

# USB network on cable plug-in: the 6.18 gadget script (udhcpd kept, replaced or stopped) and
# the command remote_ui runs (6.18 waits for the gadget start, stock starts usbeth without usb0)
python3 "$SCRIPT_DIR/test_remote_usb_gadget_sh.py"
python3 "$SCRIPT_DIR/test_remote_usb_start_cmd.py"

# Pairing entry fixes (issue #432): device info query, unavailable RF notice, Exit + Menu hold combo
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_pairing_entry" \
    "$SCRIPT_DIR/test_remote_pairing_entry.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
PAIR_ENTRY_DIR="$(mktemp -d /tmp/hng_pair_entry.XXXXXX)"
HARMONY_MOCK_DIR="$PAIR_ENTRY_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_pairing_entry"
rm -rf "$PAIR_ENTRY_DIR"

# Local day/night themes: schedule boundaries, persistence, no wake/write on a switch,
# manual preference in RF backup, and navigation. Minimal themes need no downloaded assets.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_theme_schedule" "$SCRIPT_DIR/test_remote_theme_schedule.c" \
    "${REMOTE_TEST_SRCS[@]}" -Wl,--wrap=fb_draw_text_aa -lpthread -lm
THEME_SCHEDULE_DIR=$(mktemp -d)
mkdir -p "$THEME_SCHEDULE_DIR/data/themes/light" "$THEME_SCHEDULE_DIR/data/themes/dark"
printf '{"name":"Light"}' > "$THEME_SCHEDULE_DIR/data/themes/light/theme.json"
printf '{"name":"Dark"}' > "$THEME_SCHEDULE_DIR/data/themes/dark/theme.json"
HARMONY_MOCK_DIR="$THEME_SCHEDULE_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_theme_schedule"
rm -rf "$THEME_SCHEDULE_DIR"

# Battery icon or percentage in the same slot, including each theme/font/language.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_battery_header" \
    "$SCRIPT_DIR/test_remote_battery_header.c" "${REMOTE_TEST_SRCS[@]}" \
    -Wl,--wrap=read_remote_battery,--wrap=link_quality,--wrap=ui_sleep_timer_running,--wrap=blit_png_file,--wrap=fb_draw_text_aa,--wrap=ui_wall_time -lpthread -lm
BATTERY_HEADER_DIR="$(mktemp -d /tmp/hng_battery_header.XXXXXX)"
mkdir -p "$BATTERY_HEADER_DIR/data/themes"
cp -R "$REPO_ROOT/remote/themes/." "$BATTERY_HEADER_DIR/data/themes/"
HARMONY_MOCK_DIR="$BATTERY_HEADER_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_battery_header"
rm -rf "$BATTERY_HEADER_DIR"

# The battery percentage goes on over a restart of remote_ui instead of dropping to the first
# reading under load.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_battery_restart" "$SCRIPT_DIR/test_remote_battery_restart.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
BATTERY_RESTART_DIR="$(mktemp -d /tmp/hng_battery_restart.XXXXXX)"
HARMONY_MOCK_DIR="$BATTERY_RESTART_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_battery_restart"
rm -rf "$BATTERY_RESTART_DIR"

# The send indicator: the signal bars light while a command waits for the Hub's ACK, turn red
# without one, and are redrawn on their own in every theme.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_send_indicator" \
    "$SCRIPT_DIR/test_remote_send_indicator.c" "${REMOTE_TEST_SRCS[@]}" \
    -Wl,--wrap=get_monotonic_ms,--wrap=link_quality,--wrap=read_remote_battery,--wrap=ui_wall_time,--wrap=blit_png_file,--wrap=fb_present_rect,--wrap=fb_draw_text_aa -lpthread -lm
SEND_INDICATOR_DIR="$(mktemp -d /tmp/hng_send_indicator.XXXXXX)"
mkdir -p "$SEND_INDICATOR_DIR/data/themes"
cp -R "$REPO_ROOT/remote/themes/." "$SEND_INDICATOR_DIR/data/themes/"
HARMONY_THEMES_SRC="$REPO_ROOT/remote/themes" HARMONY_MOCK_DIR="$SEND_INDICATOR_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" \
    "$BUILD_DIR/test_remote_send_indicator"
rm -rf "$SEND_INDICATOR_DIR"

# The framebuffer driver can offer just one page or lose panning on wake.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_present" "$SCRIPT_DIR/test_remote_present.c" \
    "$REPO_ROOT/payload/source/remote/remote_present.c" -Wl,--wrap=ioctl,--wrap=usleep -lpthread
"$BUILD_DIR/test_remote_present"

# Drive complete and interrupted page transitions without waiting on a real LCD.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_motion" "$SCRIPT_DIR/test_remote_motion.c" \
    "${REMOTE_TEST_SRCS[@]}" -Wl,--wrap=get_monotonic_ms,--wrap=fb_can_animate,--wrap=fb_present -lpthread -lm
"$BUILD_DIR/test_remote_motion"

# 12- or 24-hour clock: status bar (every minute, each theme/font, inside the 00:00 slot), System row, night hours, persistence.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_clock_format" \
    "$SCRIPT_DIR/test_remote_clock_format.c" "${REMOTE_TEST_SRCS[@]}" \
    -Wl,--wrap=read_remote_battery,--wrap=link_quality,--wrap=fb_draw_text_aa,--wrap=ui_wall_time -lpthread -lm
CLOCK_FORMAT_DIR="$(mktemp -d /tmp/hng_clock_format.XXXXXX)"
mkdir -p "$CLOCK_FORMAT_DIR/data/themes"
cp -R "$REPO_ROOT/remote/themes/." "$CLOCK_FORMAT_DIR/data/themes/"
HARMONY_MOCK_DIR="$CLOCK_FORMAT_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_clock_format"
rm -rf "$CLOCK_FORMAT_DIR"

# Linux 6.18 remote without remote_ui: BusyBox feeds the hardware watchdog
python3 "$SCRIPT_DIR/test_remote_rcs_watchdog.py"

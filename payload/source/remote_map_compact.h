#ifndef HARMONY_REMOTE_MAP_COMPACT_H
#define HARMONY_REMOTE_MAP_COMPACT_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*remote_map_compact_log_fn)(const char *msg);

/* One file: a stored map or layout of REMOTE_MAP_FILE_MAX bytes or more (remote_slots.h), and
 * less than the 500000 its readers took before, is rewritten compact (temporary file and rename)
 * when it then fits. Returns 1 when it was rewritten, 0 when there was nothing to do (no file, or
 * one below the limit), -1 when it was left as it is (logged: too large even compact, not valid
 * JSON, not readable or not written). log_fn NULL: the lines go to stdout. */
int remote_map_compact_file(const char *path, remote_map_compact_log_fn log_fn);

/* Every remote map and the web remote layouts in harmony_dir (normally /data/harmony):
 * remote_slot1_map.json to remote_slot<REMOTE_SLOT_MAX>_map.json, bt_remote_map.json and
 * web_remote_layouts.json. hub_daemon runs it at its start, before it serves the maps. */
void remote_maps_compact_stored(const char *harmony_dir, remote_map_compact_log_fn log_fn);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_MAP_COMPACT_H */

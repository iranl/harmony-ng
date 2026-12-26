#include "remote_ha.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_power.h"
#include "remote_stock_icons.h"
#include "remote_fb.h"
#include "remote_ui_scroll.h"

/* Settings, the Hub config and the usage counts are rewritten as a whole: to <path>.tmp, flushed
 * to flash, then renamed over the old file and the directory flushed. Writing in place truncated
 * the file first, and on UBIFS the truncate reaches flash well before the new data, so a reset
 * in between left an empty file (every setting back at its default, or no activities). On any
 * error the old file stays as it was. */
static bool write_file_safely(const char *path, const char *data, size_t len) {
    char tmp[256];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) return false;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        off += (size_t)w;
    }
    bool ok = off == len && fsync(fd) == 0;
    if (close(fd) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) {
        printf("[-] Could not write %s: %s (the previous file is kept)\n", path, strerror(errno));
        unlink(tmp);
        return false;
    }
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        strcpy(slash, "/."); /* "/data/." : the directory itself */
        int dfd = open(dir, O_RDONLY | O_CLOEXEC);
        if (dfd >= 0) {
            fsync(dfd);
            close(dfd);
        }
    }
    return true;
}

/* Icon files are checked where the renderer will load them (see remote_fs_path) */
static bool fs_readable(const char *path) {
    char buf[256];
    return access(remote_fs_path(path, buf, sizeof(buf)), R_OK) == 0;
}

void map_icon_type_to_str(uint8_t type, const char *name, char *out, size_t out_len) {
    if (!out || out_len == 0) return;
    out[0] = '\0';
    if (type >= 1 && type <= RF_ACTIVITY_ICON_COUNT) {
        strncpy(out, rf_activity_icon_keyword(type), out_len - 1);
    } else if (name && name[0]) {
        char low[64] = {0};
        for (int k = 0; name[k] && k < 63; k++) low[k] = tolower((unsigned char)name[k]);
        if (rf_names_switch_console(low)) strncpy(out, "switch", out_len - 1);
        else strncpy(out, name, out_len - 1);
    } else {
        strncpy(out, "watchtv", out_len - 1);
    }
    out[out_len - 1] = '\0';
}

/* The stock image of the same subject for a keyword added after the original 17 (NULL for
   the others), which Classic draws for it */
static const char *added_keyword_stock_icon(uint8_t type) {
    static const char *const added[RF_ACTIVITY_ICON_COUNT - 17] = {
        "1978f30f-e27f-4126-b622-fc230936ae2f_small", /* projector */
        "29281b8d-fc8d-4c13-89c4-60705b8429f9_small", /* bluray */
        "d22a587c-e45c-4b4a-9396-19396eb8e32b_small", /* satellite */
        "cedd3f0f-932a-4135-8f2d-1670550f20ee_small", /* soundbar */
        "311d40b5-6cf9-4da2-8820-e17012b852a1_small", /* hifi */
        "a12ff2be-5c15-4e5d-8e51-1f328716ef3d_small", /* netflix */
        "6d621a24-72d6-4ccd-8ed8-1114b52952ae_small", /* night */
        "ab95c212-7b27-4118-8cd3-0e595ea061d5_small", /* fireplace */
        "718b691b-df39-4787-989d-eab9d39d595e_small", /* sunrise */
        "9ccf9a96-b984-4aeb-9227-9b565ff74e06_small", /* fan */
    };
    return type > 17 && type <= RF_ACTIVITY_ICON_COUNT ? get_stock_icon_path(lookup_stock_icon_id(added[type - 18])) : NULL;
}

static bool custom_item_icon(const char *kind, const char *id, char *out, size_t len) {
    if (!id || !id[0] || strchr(id, '/') || strchr(id, '\\') ||
        strcmp(id, ".") == 0 || strcmp(id, "..") == 0) return false;
    char path[128];
    int n = snprintf(path, sizeof(path), "/data/assets/custom/%s_%s.png", kind, id);
    if (n <= 0 || (size_t)n >= sizeof(path) || !fs_readable(path)) {
        n = snprintf(path, sizeof(path), "/data/assets/custom/%s.png", id);
        if (n <= 0 || (size_t)n >= sizeof(path) || !fs_readable(path)) return false;
    }
    snprintf(out, len, "%s", path);
    return true;
}

static bool custom_index_icon(uint16_t icon_id, char *out, size_t len) {
    if (!(icon_id & 0x8000)) return false;
    char path[128];
    snprintf(path, sizeof(path), "/data/assets/custom/%u.png", (unsigned int)icon_id);
    if (!fs_readable(path)) return false;
    snprintf(out, len, "%s", path);
    return true;
}

void resolve_activity_icon_for_id(const char *activity_id, uint16_t icon_id, const char *image_key,
                                  const char *name, char *out, size_t len) {
    if (!out || !len) return;
    if (g_prefer_theme_icons && theme_item_icon("activities", activity_id, out, len)) return;
    if (custom_item_icon("activity", activity_id, out, len) || custom_index_icon(icon_id, out, len)) return;
    if (theme_item_icon("activities", activity_id, out, len)) return;
    resolve_activity_icon(icon_id & 0x8000 ? 0 : icon_id, image_key, name, out, len);
}

void resolve_activity_icon(uint16_t icon_id, const char *image_key, const char *clean_name, char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return;
    out_path[0] = '\0';

    if (custom_index_icon(icon_id, out_path, max_len)) return;
    if (icon_id > 0 && icon_id < 0x8000) {
        /* Older Hubs also send a keyword's own stock image, alias or placeholder (e.g.
           default.png, dvd.png, switch.png, or a stock GUID) as an index; a theme draws its icon
           for the keyword instead, and only other stock images are drawn as they are. */
        uint8_t key_type = image_key ? rf_activity_icon_match(image_key) : 0;
        const char *stock = get_stock_icon_path(icon_id);
        if (key_type && stock &&
            (lookup_stock_icon_id(image_key) == icon_id ||
             icon_id == lookup_stock_icon_id("default.png") ||
             rf_activity_icon_from_icon(stock) == key_type) &&
            theme_keyword_icon(rf_activity_icon_keyword(key_type), out_path, max_len)) {
            return;
        }
        if (stock && stock[0]) {
            strncpy(out_path, stock, max_len - 1);
            out_path[max_len - 1] = '\0';
            return;
        }
    }

    char base[64] = {0};
    if (image_key && image_key[0]) {
        const char *slash = strrchr(image_key, '/');
        const char *fn = slash ? slash + 1 : image_key;
        strncpy(base, fn, sizeof(base) - 1);
        char *dot = strrchr(base, '.');
        if (dot) *dot = '\0';
        size_t blen = strlen(base);
        if (blen > 6 && strcmp(base + blen - 6, "_small") == 0) {
            base[blen - 6] = '\0';
        }
    }

    if (base[0]) {
        char test_path[128];
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/activity_%s.png", base);
        if (fs_readable(test_path)) {
            strncpy(out_path, test_path, max_len - 1);
            return;
        }
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/%s.png", base);
        if (fs_readable(test_path)) {
            strncpy(out_path, test_path, max_len - 1);
            return;
        }
    }
    if (clean_name && clean_name[0]) {
        char test_path[128];
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/activity_%s.png", clean_name);
        if (fs_readable(test_path)) {
            strncpy(out_path, test_path, max_len - 1);
            return;
        }
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/%s.png", clean_name);
        if (fs_readable(test_path)) {
            strncpy(out_path, test_path, max_len - 1);
            return;
        }
    }

    char low[64] = {0};
    const char *src = base[0] ? base : (clean_name ? clean_name : "");
    for (int k = 0; src[k] && k < 63; k++) low[k] = tolower((unsigned char)src[k]);

    /* A theme draws its own icon for the keyword; chosen stock and uploaded images (above) are
       drawn as they are in every theme */
    uint8_t type = rf_activity_icon_match(low);
    if (theme_keyword_icon(rf_activity_icon_keyword(type), out_path, max_len)) return;

    const char *stock = added_keyword_stock_icon(type);
    if (stock) {
        snprintf(out_path, max_len, "%s", stock);
        return;
    }

    if (strstr(low, "watchtv") || strstr(low, "tv") || strstr(low, "television")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/3BF99E7B-9904-4AFA-8D3D-7337CD8E9BFD_small.png");
    } else if (strstr(low, "movie") || strstr(low, "cinema") || strstr(low, "stream") || strstr(low, "netflix") || strstr(low, "plex")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/BAB09C4A-E61D-4284-B1F3-84135F562217_small.png");
    } else if (rf_names_switch_console(low) || strstr(low, "game") || strstr(low, "console")) {
        if (fs_readable("/data/assets/switch.png")) {
            snprintf(out_path, max_len, "/data/assets/switch.png");
        } else if (fs_readable("/opt/luadraws/appscommon/asset/hopsactivity/9D24EB35-468B-4148-A6A2-BB764AA9609C_small.png")) {
            snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/hopsactivity/9D24EB35-468B-4148-A6A2-BB764AA9609C_small.png");
        } else {
            snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/9D24EB35-468B-4148-A6A2-BB764AA9609C_small.png");
        }
    } else if (strstr(low, "ps") || strstr(low, "playstation")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/DEC07396-B858-47E8-AE50-4AB346AF1D98_small.png");
    } else if (strstr(low, "xbox")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/xbox.png");
    } else if (strstr(low, "shield")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/shield.png");
    } else if (strstr(low, "music") || strstr(low, "audio") || strstr(low, "radio") || strstr(low, "spotify")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/72D0AAB4-2ED8-4644-84D2-0031BDAE356E_small.png");
    } else if (strstr(low, "apple")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/0F40F257-68C8-4F24-9561-3CB3441DA395_small.png");
    } else if (strstr(low, "roku")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/6EBD03B8-C815-48BE-ADBB-D36E06CAAC5E_small.png");
    } else if (strstr(low, "firetv") || strstr(low, "amazon") || strstr(low, "fire")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/5F5E0C9D-1D5A-4F6F-9DD4-243AFCCD8285_small.png");
    } else if (strstr(low, "sonos")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/sonos.png");
    } else if (strstr(low, "heos") || strstr(low, "denon")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/heos.png");
    } else if (strstr(low, "pc") || strstr(low, "computer") || strstr(low, "laptop")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/468668AB-2587-4662-9E89-CF66BD70F314_small.png");
    } else if (strstr(low, "power") || strstr(low, "off")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/116.png");
    } else {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/53469038-7E1C-4241-B9BD-BAE95CC0509C_small.png");
    }
}

bool resolve_device_icon(uint16_t icon_id, const char *icon_key, const char *dev_name, const char *dev_id, char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    out_path[0] = '\0';
    char themed[128];
    size_t theme_len = max_len < sizeof(themed) ? max_len : sizeof(themed);
    bool has_theme_icon = theme_item_icon("devices", dev_id, themed, theme_len);
    if (g_prefer_theme_icons && has_theme_icon) {
        snprintf(out_path, max_len, "%s", themed);
        return true;
    }
    if (custom_index_icon(icon_id, out_path, max_len)) return true;
    if (has_theme_icon) {
        if (!custom_item_icon("device", dev_id, out_path, max_len))
            snprintf(out_path, max_len, "%s", themed);
        return true;
    }
    if (icon_id > 0 && icon_id < 0x8000) {
        /* As for activities, a theme draws its icon for the keyword in place of the keyword's
           own stock image */
        uint8_t type = icon_key && lookup_stock_icon_id(icon_key) == icon_id ? rf_activity_icon_match(icon_key) : 0;
        if (type && theme_keyword_icon(rf_activity_icon_keyword(type), out_path, max_len)) return true;
        const char *stock = get_stock_icon_path(icon_id);
        if (stock && stock[0]) {
            strncpy(out_path, stock, max_len - 1);
            out_path[max_len - 1] = '\0';
            return true;
        }
    }

    char base[64] = {0};
    if (icon_key && icon_key[0]) {
        const char *slash = strrchr(icon_key, '/');
        const char *fn = slash ? slash + 1 : icon_key;
        strncpy(base, fn, sizeof(base) - 1);
        char *dot = strrchr(base, '.');
        if (dot) *dot = '\0';
        size_t blen = strlen(base);
        if (blen > 6 && strcmp(base + blen - 6, "_small") == 0) {
            base[blen - 6] = '\0';
        }
    }

    char test_path[128];
    if (custom_item_icon("device", dev_id, out_path, max_len)) return true;
    if (base[0]) {
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/device_%s.png", base);
        if (fs_readable(test_path)) { strncpy(out_path, test_path, max_len - 1); return true; }
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/%s.png", base);
        if (fs_readable(test_path)) { strncpy(out_path, test_path, max_len - 1); return true; }
        snprintf(test_path, sizeof(test_path), "/data/assets/%s.png", base);
        if (fs_readable(test_path)) { strncpy(out_path, test_path, max_len - 1); return true; }
    }
    if (dev_name && dev_name[0]) {
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/device_%s.png", dev_name);
        if (fs_readable(test_path)) { strncpy(out_path, test_path, max_len - 1); return true; }
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/%s.png", dev_name);
        if (fs_readable(test_path)) { strncpy(out_path, test_path, max_len - 1); return true; }
    }

    char low[64] = {0};
    const char *src = base[0] ? base : (dev_name ? dev_name : "");
    for (int k = 0; src[k] && k < 63; k++) low[k] = (char)tolower((unsigned char)src[k]);

    /* A theme draws its own icon for the keyword; Classic keeps the stock device images */
    uint8_t type = rf_activity_icon_match(low);
    if (type && theme_keyword_icon(rf_activity_icon_keyword(type), out_path, max_len)) return true;
    const char *added_stock = added_keyword_stock_icon(type);

    if (strstr(low, "shield")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/shield.png");
    } else if (strstr(low, "xbox")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/xbox.png");
    } else if (strstr(low, "ps") || strstr(low, "playstation")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/ps.png");
    } else if (strstr(low, "firetv") || strstr(low, "amazon") || rf_has_word(low, "fire")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/firetv.png");
    } else if (strstr(low, "sonos")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/sonos.png");
    } else if (strstr(low, "heos") || strstr(low, "denon") || strstr(low, "marantz")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/heos.png");
    } else if (strstr(low, "receiver") || rf_has_word(low, "avr") || rf_has_word(low, "amp") || strstr(low, "audio") || strstr(low, "soundbar")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/5.png");
    } else if (strstr(low, "watchtv") || rf_has_word(low, "tv") || strstr(low, "television") || strstr(low, "display") || strstr(low, "smarttv") || strstr(low, "oled") || strstr(low, "qled")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/1.png");
    } else if (strstr(low, "movie") || strstr(low, "dvd") || strstr(low, "blu") || strstr(low, "disc") || strstr(low, "player") || strstr(low, "stream") || strstr(low, "netflix") || strstr(low, "plex")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/10.png");
    } else if (strstr(low, "apple")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/0F40F257-68C8-4F24-9561-3CB3441DA395_small.png");
    } else if (strstr(low, "roku")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/6EBD03B8-C815-48BE-ADBB-D36E06CAAC5E_small.png");
    } else if (rf_names_switch_console(low)) {
        if (fs_readable("/data/assets/switch.png")) {
            snprintf(out_path, max_len, "/data/assets/switch.png");
        } else if (fs_readable("/opt/luadraws/appscommon/asset/hopsactivity/9D24EB35-468B-4148-A6A2-BB764AA9609C_small.png")) {
            snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/hopsactivity/9D24EB35-468B-4148-A6A2-BB764AA9609C_small.png");
        } else {
            snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/9D24EB35-468B-4148-A6A2-BB764AA9609C_small.png");
        }
    } else if (rf_has_word(low, "pc") || strstr(low, "computer") || strstr(low, "laptop")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperactivity/468668AB-2587-4662-9E89-CF66BD70F314_small.png");
    } else if (strstr(low, "light") || strstr(low, "lamp") || strstr(low, "bulb")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperHomeAutomation/bulb_on.png");
    } else if (strstr(low, "plug") || strstr(low, "outlet")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperHomeAutomation/plug_on.png");
    } else if (strstr(low, "blind") || strstr(low, "shade")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperHomeAutomation/blinds_on.png");
    } else if (added_stock) {
        snprintf(out_path, max_len, "%s", added_stock);
    } else {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/default.png");
    }
    return (out_path[0] != '\0');
}

/* A Home Assistant device the user gave no icon: the icon of its kind (light, switch, cover,
   fan, media player, scenes, thermostat), the theme's own where it has one, else the stock image (5.3) */
bool resolve_ha_type_icon(const char *group, char *out_path, size_t max_len) {
    if (!group || !group[0] || !out_path || max_len == 0) return false;
    static const struct { const char *group, *keyword, *stock; } kinds[] = {
        { "light",         "light", "/opt/luadraws/appscommon/asset/juniperHomeAutomation/bulb_on.png" },
        { "switch",        "power", "/opt/luadraws/appscommon/asset/juniperHomeAutomation/plug_on.png" },
        { "input_boolean", "power", "/opt/luadraws/appscommon/asset/juniperHomeAutomation/power_on.png" },
        { "cover",         NULL,    "/opt/luadraws/appscommon/asset/juniperHomeAutomation/blinds_on.png" },
        { "fan",           "fan",   "/opt/luadraws/appscommon/asset/juniperHomeAutomation/9CCF9A96-B984-4AEB-9227-9B565FF74E06_on.png" },
        { "media_player",  "music", "/opt/luadraws/appscommon/asset/juniperactivity/72D0AAB4-2ED8-4644-84D2-0031BDAE356E_small.png" },
        { "scene",         "power", "/opt/luadraws/appscommon/asset/juniperHomeAutomation/power_on.png" },
        { "climate",       NULL,    "/opt/luadraws/appscommon/asset/juniperHomeAutomation/thermostat_on.png" },
    };
    /* the icon chosen on the Hub for this kind wins (RF_MSG_HA_BRIDGE) */
    int idx = rf_ha_icon_index(group);
    if (idx > 0 && resolve_button_icon_id(remote_ha_icon(idx), out_path, max_len)) return true;
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        if (strcmp(group, kinds[i].group) != 0) continue;
        if (kinds[i].keyword && theme_keyword_icon(kinds[i].keyword, out_path, max_len)) return true;
        const char *stock = kinds[i].stock;
        if (!stock && kinds[i].keyword) {
            uint8_t type = rf_activity_icon_match(kinds[i].keyword);
            stock = added_keyword_stock_icon(type);
        }
        if (stock && fs_readable(stock)) {
            snprintf(out_path, max_len, "%s", stock);
            return true;
        }
        return false;
    }
    return false;
}

/* Whether a device's icon key is only its name (map_icon_type_to_str with no type: the name,
   cut to the key's size, "switch" for a console, "watchtv" with no name), not an icon of its own.
   The key of a long name is made from its first 16 or 17 bytes, those of RF_MSG_DEVICE_LIST_CHUNK,
   before RF_MSG_NAME_TAIL_CHUNK brings the rest; no keyword is that long */
static bool icon_key_from_name(const char *icon_key, const char *dev_name) {
    if (!icon_key || !icon_key[0]) return true;
    size_t klen = strlen(icon_key);
    if (klen >= 16 && dev_name && strncmp(icon_key, dev_name, klen) == 0) return true;
    char guess[sizeof(((rf_device_t *)0)->icon)];
    map_icon_type_to_str(0, dev_name, guess, sizeof(guess));
    return strcmp(icon_key, guess) == 0;
}

/* A device's icon, for a Home Assistant device (group set) with no icon of its own the icon of
   its kind before one guessed from its name */
bool resolve_device_icon_ha(uint16_t icon_id, const char *icon_key, const char *dev_name, const char *dev_id,
                            const char *ha_group, char *out_path, size_t max_len) {
    if (ha_group && ha_group[0] && icon_id == 0 && icon_key_from_name(icon_key, dev_name) &&
        !custom_item_icon("device", dev_id, out_path, max_len) &&
        resolve_ha_type_icon(ha_group, out_path, max_len)) return true;
    return resolve_device_icon(icon_id, icon_key, dev_name, dev_id, out_path, max_len);
}

bool resolve_button_icon_id(uint16_t icon_id, char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    out_path[0] = '\0';
    if (icon_id == 0) return false;
    char test_path[128];
    if (icon_id & 0x8000) {
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/%u.png", (unsigned int)icon_id);
    } else {
        const char *stock = get_stock_icon_path(icon_id);
        if (!stock || !stock[0]) return false;
        snprintf(test_path, sizeof(test_path), "%s", stock);
    }
    if (!fs_readable(test_path)) return false;
    snprintf(out_path, max_len, "%s", test_path);
    return true;
}

bool resolve_button_icon(const char *icon_key, const char *label, char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    out_path[0] = '\0';

    char low[48] = {0};
    const char *src = (icon_key && icon_key[0]) ? icon_key : (label ? label : "");
    for (int k = 0; src[k] && k < 47; k++) low[k] = tolower((unsigned char)src[k]);

    if (src[0]) {
        char test_path[128];
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/%s.png", src);
        if (fs_readable(test_path)) {
            strncpy(out_path, test_path, max_len - 1);
            return true;
        }
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/button_%s.png", src);
        if (fs_readable(test_path)) {
            strncpy(out_path, test_path, max_len - 1);
            return true;
        }
        snprintf(test_path, sizeof(test_path), "/data/assets/custom/device_%s.png", src);
        if (fs_readable(test_path)) {
            strncpy(out_path, test_path, max_len - 1);
            return true;
        }
    }

    /* Only resolve numeric command asset ID if an explicit icon_key was provided!
     * Button text labels (e.g. "1", "2", "10") are NOT icon IDs and must never
     * collide with Logitech internal commands/1.png (TV), commands/2.png (FastForward), etc. */
    if (icon_key && icon_key[0]) {
        bool is_num = (low[0] >= '0' && low[0] <= '9');
        for (int i = 0; low[i]; i++) {
            if (low[i] < '0' || low[i] > '9') { is_num = false; break; }
        }
        if (is_num && low[0]) {
            snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/%s.png", low);
            if (access(out_path, R_OK) == 0) return true;
            out_path[0] = '\0';
        }
    }

    if (strstr(low, "power") || strstr(low, "pwr") || strstr(low, "standby")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/116.png");
    } else if (strstr(low, "playpause")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/playpause.png");
    } else if (strstr(low, "play")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/113.png");
    } else if (strstr(low, "pause")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/106.png");
    } else if (strstr(low, "stop")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/footer/close.png");
    } else if (strstr(low, "ff") || strstr(low, "fastforward") || strstr(low, "fwd")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/76.png");
    } else if (strstr(low, "rew") || strstr(low, "rewind")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/131.png");
    } else if (strstr(low, "next") || strstr(low, "skipfwd") || strstr(low, "skip+")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/144.png");
    } else if (strstr(low, "prev") || strstr(low, "skiprev") || strstr(low, "skip-")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/143.png");
    } else if (strstr(low, "mute")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/91.png");
    } else if (strstr(low, "vol+") || strstr(low, "volup") || strstr(low, "volume up")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/171.png");
    } else if (strstr(low, "vol-") || strstr(low, "voldn") || strstr(low, "volume down")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/166.png");
    } else if (strstr(low, "ch+") || strstr(low, "channel up")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/52.png");
    } else if (strstr(low, "ch-") || strstr(low, "channel down")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/51.png");
    } else if (strstr(low, "home")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/195.png");
    } else if (strstr(low, "menu")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/90.png");
    } else if (strstr(low, "back") || strstr(low, "return")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/39.png");
    } else if (strstr(low, "exit")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/75.png");
    } else if (strstr(low, "info")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/85.png");
    } else if (strstr(low, "search")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/135.png");
    } else if (strstr(low, "denon") || strstr(low, "avr") || strstr(low, "receiver") || strstr(low, "amp")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/5.png");
    } else if (strstr(low, "shield")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/shield.png");
    } else if (strstr(low, "ps") || strstr(low, "playstation")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/ps.png");
    } else if (strstr(low, "xbox")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/xbox.png");
    } else if (strstr(low, "tv")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/1.png");
    } else if (strstr(low, "sonos")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/sonos.png");
    } else if (strstr(low, "firetv") || strstr(low, "fire")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperDevice/firetv.png");
    } else if (strstr(low, "light") || strstr(low, "lamp") || strstr(low, "bulb")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperHomeAutomation/bulb_on.png");
    } else if (strstr(low, "plug")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperHomeAutomation/plug_on.png");
    } else if (strstr(low, "blind") || strstr(low, "shade")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/juniperHomeAutomation/blinds_on.png");
    } else if (strstr(low, "numpad") || strstr(low, "123")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/numpad.png");
    } else if (strstr(low, "seq") || strstr(low, "macro")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/sequence.png");
    } else if (strstr(low, "red")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/127.png");
    } else if (strstr(low, "green")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/83.png");
    } else if (strstr(low, "yellow")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/172.png");
    } else if (strstr(low, "blue")) {
        snprintf(out_path, max_len, "/opt/luadraws/appscommon/asset/commands/40.png");
    } else {
        return false;
    }
    return true;
}

void load_activities(void) {
    g_activity_count = 0;
    FILE *f = fopen(ACTIVITY_JSON_FILE, "r");
    if (!f) return;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return; }

    char *buf = malloc(sz + 1);
    if (!buf) { fclose(f); return; }
    size_t rd = fread(buf, 1, sz, f);
    buf[rd] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return;

    cJSON *acts = cJSON_GetObjectItem(root, "activities");
    if (acts && cJSON_IsArray(acts)) {
        cJSON *item = NULL;
        cJSON_ArrayForEach(item, acts) {
            if (g_activity_count >= MAX_ACTIVITIES - 1) break;
            cJSON *j_name = cJSON_GetObjectItem(item, "name");
            cJSON *j_id = cJSON_GetObjectItem(item, "id");
            cJSON *j_type = cJSON_GetObjectItem(item, "type");
            cJSON *j_icon = cJSON_GetObjectItem(item, "icon");

            if (j_name && j_id) {
                const char *name = j_name->valuestring;
                const char *id = j_id->valuestring;
                if (!name || !id) continue;
                if (strcmp(id, "-1") == 0) continue;

                strncpy(g_activities[g_activity_count].id, id, sizeof(g_activities[0].id) - 1);
                strncpy(g_activities[g_activity_count].name, name, sizeof(g_activities[0].name) - 1);

                const char *img_key = (j_icon && j_icon->valuestring) ? j_icon->valuestring : (j_type ? j_type->valuestring : "");
                resolve_activity_icon_for_id(id, 0, img_key, name, g_activities[g_activity_count].icon_path,
                                             sizeof(g_activities[0].icon_path));
                g_activity_count++;
            }
        }
    }
    cJSON_Delete(root);

}

void init_act_triggers(void) {
    g_act_trigger_count = 1;
    strncpy(g_act_triggers[0].button_name, "PwrOff", sizeof(g_act_triggers[0].button_name) - 1);
    g_act_triggers[0].rf_key_code = 0x01EC;
    g_act_triggers[0].atype = 0x03;
    strncpy(g_act_triggers[0].target_act_id, "-1", sizeof(g_act_triggers[0].target_act_id) - 1);
}

void add_act_trigger(const rf_button_t *b) {
    if (b->context_type != 0x00 || b->action_type < 0x02 || b->action_type > RF_ATYPE_SLEEP_MENU) return;
    activity_trigger_btn_t *t = &g_act_triggers[g_act_trigger_count];
    /* a chunk sent again after a lost ACK must not add the trigger a second time */
    for (int i = 0; i < g_act_trigger_count; i++) {
        if (g_act_triggers[i].atype == b->action_type &&
            strncmp(g_act_triggers[i].button_name, b->label, sizeof(t->button_name) - 1) == 0 &&
            strncmp(g_act_triggers[i].target_act_id, b->context_id, sizeof(t->target_act_id) - 1) == 0) return;
    }
    if (g_act_trigger_count >= MAX_ACT_TRIGGERS) return;
    memset(t, 0, sizeof(*t));
    strncpy(t->button_name, b->label, sizeof(t->button_name) - 1);
    t->atype = b->action_type;
    strncpy(t->target_act_id, b->context_id, sizeof(t->target_act_id) - 1);
    if (strcasecmp(t->button_name, "PwrOff") == 0 || strcasecmp(t->button_name, "PowerOff") == 0) {
        t->rf_key_code = 0x01EC;
    }
    g_act_trigger_count++;
}

void save_rf_config(void) {
    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddNumberToObject(root, "version", g_config_version);
    cJSON_AddNumberToObject(root, "slot", g_remote_slot);
    cJSON *jon = cJSON_AddArrayToObject(root, "off_nav_keys"); /* context "-1": no activity running */
    for (int k = 0; jon && k < RF_NAV_ROLE_COUNT; k++) cJSON_AddItemToArray(jon, cJSON_CreateNumber(g_off_nav_keys[k]));

    cJSON *acts = cJSON_AddArrayToObject(root, "activities");
    for (int i = 0; i < g_rf_activity_count; i++) {
        cJSON *a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "id", g_rf_activities[i].id);
        cJSON_AddStringToObject(a, "name", g_rf_activities[i].name);
        if (g_rf_activities[i].icon[0]) {
            cJSON_AddStringToObject(a, "icon", g_rf_activities[i].icon);
        }
        if (g_rf_activities[i].icon_id > 0) {
            cJSON_AddNumberToObject(a, "icon_id", g_rf_activities[i].icon_id);
        }
        if (g_rf_activities[i].dev_count > 0) {
            cJSON *jd = cJSON_AddArrayToObject(a, "devs");
            for (int d = 0; d < g_rf_activities[i].dev_count; d++) {
                cJSON_AddItemToArray(jd, cJSON_CreateNumber(g_rf_activities[i].devs[d]));
            }
        }
        if (g_rf_activities[i].ui_flags) {
            cJSON_AddNumberToObject(a, "ui_flags", g_rf_activities[i].ui_flags);
        }
        for (int r = 0; r < RF_NAV_ROLE_COUNT; r++) {
            if (!g_rf_activities[i].nav_keys[r]) continue;
            cJSON *jn = cJSON_AddArrayToObject(a, "nav_keys");
            for (int k = 0; jn && k < RF_NAV_ROLE_COUNT; k++)
                cJSON_AddItemToArray(jn, cJSON_CreateNumber(g_rf_activities[i].nav_keys[k]));
            break;
        }
        cJSON_AddItemToArray(acts, a);
    }

    cJSON *devs = cJSON_AddArrayToObject(root, "devices");
    for (int i = 0; i < g_rf_device_count; i++) {
        cJSON *d = cJSON_CreateObject();
        cJSON_AddStringToObject(d, "id", g_rf_devices[i].id);
        cJSON_AddStringToObject(d, "name", g_rf_devices[i].name);
        if (g_rf_devices[i].icon[0]) {
            cJSON_AddStringToObject(d, "icon", g_rf_devices[i].icon);
        }
        if (g_rf_devices[i].icon_id > 0) {
            cJSON_AddNumberToObject(d, "icon_id", g_rf_devices[i].icon_id);
        }
        /* One pass over the table per device: it holds up to MAX_RF_DEV_CMDS names */
        const char *names[256] = {0};
        uint16_t icon_ids[256] = {0};
        uint8_t cmd_flags[256] = {0};
        int max_idx = -1;
        int has_icons = 0;
        for (int c = 0; c < g_rf_dev_cmd_count; c++) {
            if (g_rf_dev_cmds[c].dev_idx != i) continue;
            uint8_t ci = g_rf_dev_cmds[c].cmd_idx;
            names[ci] = g_rf_dev_cmds[c].name;
            icon_ids[ci] = g_rf_dev_cmds[c].icon_id;
            cmd_flags[ci] = g_rf_dev_cmds[c].flags;
            if (icon_ids[ci] || cmd_flags[ci]) has_icons = 1;
            if (ci > max_idx) max_idx = ci;
        }
        if (max_idx >= 0) {
            cJSON *cmds = cJSON_AddArrayToObject(d, "commands");
            for (int k = 0; k <= max_idx; k++) {
                cJSON_AddItemToArray(cmds, cJSON_CreateString(names[k] ? names[k] : ""));
            }
            if (has_icons) {
                cJSON *cicons = cJSON_AddArrayToObject(d, "command_icons");
                for (int k = 0; k <= max_idx; k++) {
                    if (!icon_ids[k] && !cmd_flags[k]) continue;
                    cJSON *entry = cJSON_CreateArray();
                    cJSON_AddItemToArray(entry, cJSON_CreateNumber(k));
                    cJSON_AddItemToArray(entry, cJSON_CreateNumber(icon_ids[k]));
                    cJSON_AddItemToArray(entry, cJSON_CreateNumber(cmd_flags[k]));
                    cJSON_AddItemToArray(cicons, entry);
                }
            }
        }
        remote_ha_save(d, i);
        cJSON_AddItemToArray(devs, d);
    }

    cJSON *btns = cJSON_AddArrayToObject(root, "buttons");
    for (int i = 0; i < g_rf_button_count; i++) {
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "ctx", g_rf_buttons[i].context_id);
        cJSON_AddStringToObject(b, "label", g_rf_buttons[i].label);
        cJSON_AddNumberToObject(b, "ctype", g_rf_buttons[i].context_type);
        cJSON_AddNumberToObject(b, "atype", g_rf_buttons[i].action_type);
        cJSON_AddNumberToObject(b, "bidx", g_rf_buttons[i].btn_index);
        if (g_rf_buttons[i].icon_key[0]) {
            cJSON_AddStringToObject(b, "icon", g_rf_buttons[i].icon_key);
        }
        if (g_rf_buttons[i].icon_id) {
            cJSON_AddNumberToObject(b, "icon_id", g_rf_buttons[i].icon_id);
        }
        if (g_rf_buttons[i].width) {
            cJSON_AddNumberToObject(b, "width", g_rf_buttons[i].width);
        }
        if (g_rf_buttons[i].icon_only) {
            cJSON_AddNumberToObject(b, "icon_only", g_rf_buttons[i].icon_only);
        }
        if (g_rf_buttons[i].confirm) {
            cJSON_AddNumberToObject(b, "confirm", g_rf_buttons[i].confirm);
        }
        if (g_rf_buttons[i].has_long) {
            cJSON_AddNumberToObject(b, "long", g_rf_buttons[i].has_long);
        }
        if (g_rf_buttons[i].has_double) {
            cJSON_AddNumberToObject(b, "double", g_rf_buttons[i].has_double);
        }
        cJSON_AddItemToArray(btns, b);
    }

    if (g_confirm_key_count > 0) {
        cJSON *cks = cJSON_AddArrayToObject(root, "confirm_keys");
        for (int i = 0; i < g_confirm_key_count; i++) {
            cJSON *ck = cJSON_CreateObject();
            cJSON_AddStringToObject(ck, "ctx", g_confirm_keys[i].ctx);
            cJSON_AddNumberToObject(ck, "code", g_confirm_keys[i].code);
            if (g_confirm_keys[i].off) cJSON_AddBoolToObject(ck, "off", 1);
            cJSON_AddItemToArray(cks, ck);
        }
    }

    cJSON *steps = cJSON_AddArrayToObject(root, "steps");
    for (int i = 0; i < g_rf_step_count; i++) {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddStringToObject(s, "aid", g_rf_steps[i].act_id);
        cJSON_AddNumberToObject(s, "idx", g_rf_steps[i].step_idx);
        cJSON_AddNumberToObject(s, "tot", g_rf_steps[i].total_steps);
        cJSON_AddNumberToObject(s, "del", g_rf_steps[i].delay_ms);
        cJSON_AddStringToObject(s, "name", g_rf_steps[i].name);
        if (g_rf_steps[i].warm_dev) cJSON_AddNumberToObject(s, "wdev", g_rf_steps[i].warm_dev);
        cJSON_AddItemToArray(steps, s);
    }

    char *json = cJSON_PrintUnformatted(root);
    if (json) {
        char *existing = NULL;
        FILE *rf = fopen(RF_CONFIG_FILE, "r");
        if (rf) {
            fseek(rf, 0, SEEK_END);
            long sz = ftell(rf);
            fseek(rf, 0, SEEK_SET);
            if (sz > 0 && sz < 524288) {
                existing = malloc(sz + 1);
                if (existing) {
                    size_t rd = fread(existing, 1, sz, rf);
                    existing[rd] = '\0';
                }
            }
            fclose(rf);
        }
        if (!existing || strcmp(existing, json) != 0) {
            write_file_safely(RF_CONFIG_FILE, json, strlen(json));
        }
        if (existing) free(existing);
        free(json);
    }
    cJSON_Delete(root);
}

void load_rf_config(void) {
    char fs_path[256];
    FILE *f = fopen(remote_fs_path(RF_CONFIG_FILE, fs_path, sizeof(fs_path)), "r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 524288) { fclose(f); return; }
    char *buf = malloc(sz + 1);
    if (!buf) { fclose(f); return; }
    size_t rd = fread(buf, 1, sz, f);
    buf[rd] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return;

    cJSON *j_ver = cJSON_GetObjectItem(root, "version");
    if (j_ver && cJSON_IsNumber(j_ver)) g_config_version = (uint8_t)j_ver->valueint;

    cJSON *j_slot = cJSON_GetObjectItem(root, "slot");
    if (j_slot && cJSON_IsNumber(j_slot) && j_slot->valueint >= 1 && j_slot->valueint <= 15) {
        g_remote_slot = (uint8_t)j_slot->valueint;
    }
    cJSON *jon = cJSON_GetObjectItem(root, "off_nav_keys");
    for (int k = 0; k < RF_NAV_ROLE_COUNT; k++) {
        cJSON *jk = cJSON_IsArray(jon) ? cJSON_GetArrayItem(jon, k) : NULL;
        g_off_nav_keys[k] = cJSON_IsNumber(jk) ? (uint16_t)jk->valueint : 0;
    }

    cJSON *acts = cJSON_GetObjectItem(root, "activities");
    g_rf_activity_count = 0;
    if (acts && cJSON_IsArray(acts)) {
        cJSON *a = NULL;
        cJSON_ArrayForEach(a, acts) {
            if (g_rf_activity_count >= MAX_RF_ACTIVITIES) break;
            cJSON *jid = cJSON_GetObjectItem(a, "id");
            cJSON *jname = cJSON_GetObjectItem(a, "name");
            cJSON *jico = cJSON_GetObjectItem(a, "icon");
            char act_id_str[32] = {0};
            if (jid && cJSON_IsString(jid)) {
                strncpy(act_id_str, jid->valuestring, sizeof(act_id_str) - 1);
            } else if (jid && cJSON_IsNumber(jid)) {
                snprintf(act_id_str, sizeof(act_id_str), "%lld", (long long)jid->valuedouble);
            }
            if (act_id_str[0] && jname && cJSON_IsString(jname)) {
                copy_str(g_rf_activities[g_rf_activity_count].id, sizeof(g_rf_activities[0].id), act_id_str);
                strncpy(g_rf_activities[g_rf_activity_count].name, jname->valuestring, sizeof(g_rf_activities[0].name) - 1);
                g_rf_activities[g_rf_activity_count].name[sizeof(g_rf_activities[0].name) - 1] = '\0';
                if (jico && cJSON_IsString(jico) && jico->valuestring[0]) {
                    strncpy(g_rf_activities[g_rf_activity_count].icon, jico->valuestring, sizeof(g_rf_activities[0].icon) - 1);
                    g_rf_activities[g_rf_activity_count].icon[sizeof(g_rf_activities[0].icon) - 1] = '\0';
                } else {
                    map_icon_type_to_str(0, g_rf_activities[g_rf_activity_count].name, g_rf_activities[g_rf_activity_count].icon, sizeof(g_rf_activities[0].icon));
                }
                cJSON *j_icon_id = cJSON_GetObjectItem(a, "icon_id");
                g_rf_activities[g_rf_activity_count].icon_id = (j_icon_id && cJSON_IsNumber(j_icon_id)) ? (uint16_t)j_icon_id->valueint : 0;
                rf_activity_t *ra = &g_rf_activities[g_rf_activity_count];
                ra->dev_count = 0;
                cJSON *jd = NULL;
                cJSON_ArrayForEach(jd, cJSON_GetObjectItem(a, "devs")) {
                    if (ra->dev_count < MAX_RF_DEVICES && cJSON_IsNumber(jd)) ra->devs[ra->dev_count++] = (uint8_t)jd->valueint;
                }
                cJSON *juif = cJSON_GetObjectItem(a, "ui_flags");
                ra->ui_flags = (juif && cJSON_IsNumber(juif)) ? (uint8_t)juif->valueint : 0;
                memset(ra->nav_keys, 0, sizeof(ra->nav_keys));
                cJSON *jnk = cJSON_GetObjectItem(a, "nav_keys");
                for (int k = 0; k < RF_NAV_ROLE_COUNT && cJSON_IsArray(jnk); k++) {
                    cJSON *jk = cJSON_GetArrayItem(jnk, k);
                    if (cJSON_IsNumber(jk)) ra->nav_keys[k] = (uint16_t)jk->valueint;
                }
                g_rf_activity_count++;
            }
        }
    }

    cJSON *devs = cJSON_GetObjectItem(root, "devices");
    g_rf_device_count = 0;
    g_rf_dev_cmd_count = 0;
    remote_ha_clear();
    if (devs && cJSON_IsArray(devs)) {
        cJSON *d = NULL;
        cJSON_ArrayForEach(d, devs) {
            if (g_rf_device_count >= MAX_RF_DEVICES) break;
            cJSON *jid = cJSON_GetObjectItem(d, "id");
            cJSON *jname = cJSON_GetObjectItem(d, "name");
            char dev_id_str[32] = {0};
            if (jid && cJSON_IsString(jid)) {
                strncpy(dev_id_str, jid->valuestring, sizeof(dev_id_str) - 1);
            } else if (jid && cJSON_IsNumber(jid)) {
                snprintf(dev_id_str, sizeof(dev_id_str), "%lld", (long long)jid->valuedouble);
            }
            if (dev_id_str[0] && jname && cJSON_IsString(jname)) {
                copy_str(g_rf_devices[g_rf_device_count].id, sizeof(g_rf_devices[0].id), dev_id_str);
                strncpy(g_rf_devices[g_rf_device_count].name, jname->valuestring, sizeof(g_rf_devices[0].name) - 1);
                g_rf_devices[g_rf_device_count].name[sizeof(g_rf_devices[0].name) - 1] = '\0';
                cJSON *jico = cJSON_GetObjectItem(d, "icon");
                if (jico && cJSON_IsString(jico) && jico->valuestring[0]) {
                    strncpy(g_rf_devices[g_rf_device_count].icon, jico->valuestring, sizeof(g_rf_devices[0].icon) - 1);
                    g_rf_devices[g_rf_device_count].icon[sizeof(g_rf_devices[0].icon) - 1] = '\0';
                } else {
                    map_icon_type_to_str(0, g_rf_devices[g_rf_device_count].name, g_rf_devices[g_rf_device_count].icon, sizeof(g_rf_devices[0].icon));
                }
                cJSON *j_dev_icon_id = cJSON_GetObjectItem(d, "icon_id");
                g_rf_devices[g_rf_device_count].icon_id = (j_dev_icon_id && cJSON_IsNumber(j_dev_icon_id)) ? (uint16_t)j_dev_icon_id->valueint : 0;
                int k = 0;
                cJSON *jc = NULL;
                cJSON_ArrayForEach(jc, cJSON_GetObjectItem(d, "commands")) {
                    if (k > 255) break;
                    if (cJSON_IsString(jc) && jc->valuestring[0]) store_rf_dev_cmd(g_rf_device_count, k, jc->valuestring);
                    k++;
                }
                cJSON *jci = NULL;
                cJSON_ArrayForEach(jci, cJSON_GetObjectItem(d, "command_icons")) {
                    if (!cJSON_IsArray(jci) || cJSON_GetArraySize(jci) < 3) continue;
                    const cJSON *ji0 = cJSON_GetArrayItem(jci, 0);
                    const cJSON *ji1 = cJSON_GetArrayItem(jci, 1);
                    const cJSON *ji2 = cJSON_GetArrayItem(jci, 2);
                    if (!cJSON_IsNumber(ji0) || !cJSON_IsNumber(ji1) || !cJSON_IsNumber(ji2)) continue;
                    int ci = ji0->valueint;
                    if (ci < 0 || ci > 255) continue;
                    for (int m = 0; m < g_rf_dev_cmd_count; m++) {
                        if (g_rf_dev_cmds[m].dev_idx == g_rf_device_count && g_rf_dev_cmds[m].cmd_idx == (uint8_t)ci) {
                            g_rf_dev_cmds[m].icon_id = (uint16_t)(ji1->valueint & 0xFFFF);
                            g_rf_dev_cmds[m].flags = (uint8_t)(ji2->valueint & (RF_BTN_FLAG_ICON_ONLY | RF_BTN_FLAG_CONFIRM));
                            break;
                        }
                    }
                }
                remote_ha_load(d, g_rf_device_count);
                g_rf_device_count++;
            }
        }
    }

    cJSON *btns = cJSON_GetObjectItem(root, "buttons");
    g_rf_button_count = 0;
    /* The start, stop and Help keys come from the saved buttons too: a restart keeps them */
    init_act_triggers();
    if (btns && cJSON_IsArray(btns)) {
        cJSON *b = NULL;
        cJSON_ArrayForEach(b, btns) {
            if (g_rf_button_count >= MAX_RF_BUTTONS) break;
            cJSON *jctx = cJSON_GetObjectItem(b, "ctx");
            cJSON *jlbl = cJSON_GetObjectItem(b, "label");
            cJSON *jctype = cJSON_GetObjectItem(b, "ctype");
            cJSON *jatype = cJSON_GetObjectItem(b, "atype");
            cJSON *jico = cJSON_GetObjectItem(b, "icon");
            if (jctx && jlbl && cJSON_IsString(jctx) && cJSON_IsString(jlbl)) {
                strncpy(g_rf_buttons[g_rf_button_count].context_id, jctx->valuestring, 12);
                g_rf_buttons[g_rf_button_count].context_id[12] = '\0';
                rf_label_copy(g_rf_buttons[g_rf_button_count].label, sizeof(g_rf_buttons[0].label), jlbl->valuestring);
                g_rf_buttons[g_rf_button_count].context_type = jctype ? (uint8_t)jctype->valueint : 0;
                g_rf_buttons[g_rf_button_count].action_type = jatype ? (uint8_t)jatype->valueint : 1;
                cJSON *jbidx = cJSON_GetObjectItem(b, "bidx");
                if (jbidx && cJSON_IsNumber(jbidx)) {
                    g_rf_buttons[g_rf_button_count].btn_index = (uint8_t)jbidx->valueint;
                } else {
                    uint8_t auto_idx = 0;
                    for (int k = 0; k < g_rf_button_count; k++) {
                        if (g_rf_buttons[k].context_type == g_rf_buttons[g_rf_button_count].context_type &&
                            strcmp(g_rf_buttons[k].context_id, g_rf_buttons[g_rf_button_count].context_id) == 0) {
                            auto_idx++;
                        }
                    }
                    g_rf_buttons[g_rf_button_count].btn_index = auto_idx;
                }
                if (jico && cJSON_IsString(jico) && jico->valuestring[0]) {
                    strncpy(g_rf_buttons[g_rf_button_count].icon_key, jico->valuestring, sizeof(g_rf_buttons[0].icon_key) - 1);
                    g_rf_buttons[g_rf_button_count].icon_key[sizeof(g_rf_buttons[0].icon_key) - 1] = '\0';
                } else {
                    g_rf_buttons[g_rf_button_count].icon_key[0] = '\0';
                }
                cJSON *jicid = cJSON_GetObjectItem(b, "icon_id");
                g_rf_buttons[g_rf_button_count].icon_id =
                    (jicid && cJSON_IsNumber(jicid) && jicid->valueint > 0 && jicid->valueint <= 0xFFFF)
                        ? (uint16_t)jicid->valueint : 0;
                cJSON *jw = cJSON_GetObjectItem(b, "width");
                cJSON *jio = cJSON_GetObjectItem(b, "icon_only");
                cJSON *jcf = cJSON_GetObjectItem(b, "confirm");
                cJSON *jlg = cJSON_GetObjectItem(b, "long"); /* neither in a file saved before they were kept */
                cJSON *jdb = cJSON_GetObjectItem(b, "double");
                g_rf_buttons[g_rf_button_count].width = (jw && cJSON_IsNumber(jw)) ? (uint8_t)(jw->valueint & RF_BTN_WIDTH_MASK) : 0;
                g_rf_buttons[g_rf_button_count].icon_only = (jio && (cJSON_IsTrue(jio) || (cJSON_IsNumber(jio) && jio->valueint != 0))) ? 1 : 0;
                g_rf_buttons[g_rf_button_count].confirm = (jcf && (cJSON_IsTrue(jcf) || (cJSON_IsNumber(jcf) && jcf->valueint != 0))) ? 1 : 0;
                g_rf_buttons[g_rf_button_count].ui_state = RF_UI_STATE_UNKNOWN; /* the Hub sends it again */
                g_rf_buttons[g_rf_button_count].ui_level = RF_UI_LEVEL_NONE;
                g_rf_buttons[g_rf_button_count].has_long = (jlg && cJSON_IsNumber(jlg) && jlg->valueint != 0) ? 1 : 0;
                g_rf_buttons[g_rf_button_count].has_double = (jdb && cJSON_IsNumber(jdb) && jdb->valueint != 0) ? 1 : 0;
                add_act_trigger(&g_rf_buttons[g_rf_button_count]);
                g_rf_button_count++;
            }
        }
    }

    cJSON *cks = cJSON_GetObjectItem(root, "confirm_keys");
    g_confirm_key_count = 0;
    if (cks && cJSON_IsArray(cks)) {
        cJSON *ck = NULL;
        cJSON_ArrayForEach(ck, cks) {
            if (g_confirm_key_count >= MAX_CONFIRM_KEYS) break;
            cJSON *jctx = cJSON_GetObjectItem(ck, "ctx");
            cJSON *jcd = cJSON_GetObjectItem(ck, "code");
            if (jctx && cJSON_IsString(jctx) && jcd && cJSON_IsNumber(jcd) && jcd->valueint > 0) {
                copy_str(g_confirm_keys[g_confirm_key_count].ctx, sizeof(g_confirm_keys[0].ctx), jctx->valuestring);
                g_confirm_keys[g_confirm_key_count].code = (uint16_t)jcd->valueint;
                g_confirm_keys[g_confirm_key_count].off = cJSON_IsTrue(cJSON_GetObjectItem(ck, "off"));
                g_confirm_key_count++;
            }
        }
    }

    cJSON *steps = cJSON_GetObjectItem(root, "steps");
    g_rf_step_count = 0;
    if (steps && cJSON_IsArray(steps)) {
        cJSON *s = NULL;
        cJSON_ArrayForEach(s, steps) {
            if (g_rf_step_count >= MAX_RF_STEPS) break;
            cJSON *jaid = cJSON_GetObjectItem(s, "aid");
            cJSON *jidx = cJSON_GetObjectItem(s, "idx");
            cJSON *jtot = cJSON_GetObjectItem(s, "tot");
            cJSON *jdel = cJSON_GetObjectItem(s, "del");
            cJSON *jname = cJSON_GetObjectItem(s, "name");
            if (jaid && jname && cJSON_IsString(jaid) && cJSON_IsString(jname)) {
                strncpy(g_rf_steps[g_rf_step_count].act_id, jaid->valuestring, sizeof(g_rf_steps[0].act_id) - 1);
                g_rf_steps[g_rf_step_count].act_id[sizeof(g_rf_steps[0].act_id) - 1] = '\0';
                g_rf_steps[g_rf_step_count].step_idx = jidx ? (uint8_t)jidx->valueint : 0;
                g_rf_steps[g_rf_step_count].total_steps = jtot ? (uint8_t)jtot->valueint : 1;
                g_rf_steps[g_rf_step_count].delay_ms = jdel ? (uint16_t)jdel->valueint : 1000;
                strncpy(g_rf_steps[g_rf_step_count].name, jname->valuestring, sizeof(g_rf_steps[0].name) - 1);
                g_rf_steps[g_rf_step_count].name[sizeof(g_rf_steps[0].name) - 1] = '\0';
                cJSON *jwdev = cJSON_GetObjectItem(s, "wdev");
                g_rf_steps[g_rf_step_count].warm_dev = cJSON_IsNumber(jwdev) ? (uint8_t)jwdev->valueint : 0;
                g_rf_step_count++;
            }
        }
    }

    cJSON_Delete(root);
    g_has_hub_config = (g_rf_activity_count > 0);
    if (g_has_hub_config) build_activity_list();
}

static void sort_activity_list(void);

/* Index of an activity id in the rebuilt list, -1 if it is gone */
static int activity_index_of(const char *id) {
    if (!id[0]) return -1;
    for (int i = 0; i < g_activity_count; i++) {
        if (strcmp(g_activities[i].id, id) == 0) return i;
    }
    return -1;
}

void build_activity_list(void) {
    /* The home selection and a pending confirmation are indexes into this list: keep them on the
       same activity, since the new list can be shorter or in another order */
    char sel_id[sizeof(g_activities[0].id)] = "";
    char pend_id[sizeof(g_activities[0].id)] = "";
    if (g_selected_activity >= 0 && g_selected_activity < g_activity_count)
        copy_str(sel_id, sizeof(sel_id), g_activities[g_selected_activity].id);
    if (g_confirm_pending_idx >= 0 && g_confirm_pending_idx < g_activity_count)
        copy_str(pend_id, sizeof(pend_id), g_activities[g_confirm_pending_idx].id);

    g_activity_count = 0;
    for (int i = 0; i < g_rf_activity_count && g_activity_count < MAX_ACTIVITIES; i++) {
        copy_str(g_activities[g_activity_count].id, sizeof(g_activities[0].id), g_rf_activities[i].id);
        strncpy(g_activities[g_activity_count].name, g_rf_activities[i].name, sizeof(g_activities[0].name) - 1);
        resolve_activity_icon_for_id(g_rf_activities[i].id, g_rf_activities[i].icon_id,
                                     g_rf_activities[i].icon, g_rf_activities[i].name,
                                     g_activities[g_activity_count].icon_path,
                                     sizeof(g_activities[0].icon_path));
        g_activity_count++;
    }
    sort_activity_list();

    int sel = activity_index_of(sel_id);
    if (sel >= 0) g_selected_activity = sel;
    else if (g_selected_activity >= g_activity_count) g_selected_activity = g_activity_count > 0 ? g_activity_count - 1 : 0;
    if (g_confirm_pending_idx >= 0) {
        g_confirm_pending_idx = activity_index_of(pend_id);
        if (g_confirm_pending_idx < 0) {
            g_confirm_pending_deadline_ms = 0;
            g_confirm_restart = false;
        }
    }
}

/* Activity starts on this remote, for the "most used first" order: id=count lines */
#define ACTIVITY_USAGE_FILE "/data/remote_activity_usage.conf"
static struct { char id[32]; unsigned count; } g_usage[MAX_ACTIVITIES * 2];
static int g_usage_len;
/* The counts change on every activity start; they are written to flash by
 * flush_activity_usage() when the screen blanks, before a suspend and on a clean exit */
static bool g_usage_dirty;
static pthread_mutex_t g_usage_mutex = PTHREAD_MUTEX_INITIALIZER;

static unsigned activity_uses(const char *id) {
    for (int i = 0; i < g_usage_len; i++) {
        if (strcmp(g_usage[i].id, id) == 0) return g_usage[i].count;
    }
    return 0;
}

void load_activity_usage(void) {
    FILE *f = fopen(ACTIVITY_USAGE_FILE, "r");
    if (!f) return;
    char line[64];
    g_usage_len = 0;
    while (g_usage_len < (int)(sizeof(g_usage) / sizeof(g_usage[0])) && fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%31[^=]=%u", g_usage[g_usage_len].id, &g_usage[g_usage_len].count) == 2) g_usage_len++;
    }
    fclose(f);
}

/* Most used first when that order is chosen; equal counts keep the web UI's order */
static void sort_activity_list(void) {
    if (g_activity_order != ACTIVITY_ORDER_MOST_USED) return;
    for (int i = 1; i < g_activity_count; i++) {
        activity_item_t item = g_activities[i];
        unsigned uses = activity_uses(item.id);
        int j = i - 1;
        while (j >= 0 && activity_uses(g_activities[j].id) < uses) {
            g_activities[j + 1] = g_activities[j];
            j--;
        }
        g_activities[j + 1] = item;
    }
}

void flush_activity_usage(void) {
    pthread_mutex_lock(&g_usage_mutex);
    if (g_usage_dirty) {
        char buf[sizeof(g_usage) / sizeof(g_usage[0]) * (sizeof(g_usage[0].id) + 12)];
        size_t len = 0;
        for (int k = 0; k < g_usage_len; k++) {
            len += (size_t)snprintf(buf + len, sizeof(buf) - len, "%s=%u\n", g_usage[k].id, g_usage[k].count);
        }
        if (write_file_safely(ACTIVITY_USAGE_FILE, buf, len)) g_usage_dirty = false;
    }
    pthread_mutex_unlock(&g_usage_mutex);
}

void record_activity_start(const char *id) {
    if (!id || !id[0] || strcmp(id, "-1") == 0) return;
    pthread_mutex_lock(&g_usage_mutex);
    int i = 0;
    while (i < g_usage_len && strcmp(g_usage[i].id, id) != 0) i++;
    if (i == g_usage_len) {
        if (g_usage_len == (int)(sizeof(g_usage) / sizeof(g_usage[0]))) {
            pthread_mutex_unlock(&g_usage_mutex);
            return;
        }
        snprintf(g_usage[i].id, sizeof(g_usage[i].id), "%s", id);
        g_usage[i].count = 0;
        g_usage_len++;
    }
    g_usage[i].count++;
    /* Written later (flush_activity_usage), not on every start: that rewrote the file on NAND
     * each time an activity was started */
    g_usage_dirty = true;
    pthread_mutex_unlock(&g_usage_mutex);

    /* Re-sort now, keeping the selection on the same activity */
    if (g_activity_order != ACTIVITY_ORDER_MOST_USED) return;
    pthread_mutex_lock(&g_render_mutex);
    char sel[sizeof(g_activities[0].id)] = "";
    if (g_selected_activity >= 0 && g_selected_activity < g_activity_count) {
        snprintf(sel, sizeof(sel), "%s", g_activities[g_selected_activity].id);
    }
    sort_activity_list();
    for (int k = 0; k < g_activity_count; k++) {
        if (strcmp(g_activities[k].id, sel) == 0) g_selected_activity = k;
    }
    pthread_mutex_unlock(&g_render_mutex);
}

static void apply_theme_visual(const char *name, bool scheduled) {
    /* A scheduled palette can have the requested name but still use manual navigation. */
    if (name && !strcmp(name, g_theme.name) && (scheduled || !strcmp(name, g_theme_manual))) return;
    pthread_mutex_lock(&g_render_mutex); /* the old theme's fonts are freed */
    theme_layout_t manual_layout = g_theme.layout;
    bool footer = g_theme.footer_navigation;
    bool help = g_theme.footer_help;
    bool telephone = g_theme.telephone_keypad;
    theme_load(name);
    /* Day/night changes must never remap navigation during use. */
    if (scheduled) {
        g_theme.layout = manual_layout;
        g_theme.footer_navigation = footer;
        g_theme.footer_help = help;
        g_theme.telephone_keypad = telephone;
    } else if (footer != g_theme.footer_navigation || telephone != g_theme.telephone_keypad) {
        home_scroll_cancel();
        list_scroll_cancel();
        g_numpad_sel = 0;
    }
    /* Re-resolve icons from memory: a settings push can arrive mid-sync, and the file still
       holds the old config */
    if (g_has_hub_config) build_activity_list();
    else load_activities();
    load_wallpaper_asset();
    pthread_mutex_unlock(&g_render_mutex);
    g_screen_dirty = true;
}

void theme_reload(const char *name) {
    if (!name) return;
    char copy[32];
    snprintf(copy, sizeof(copy), "%s", name);
    bool scheduled = strcmp(copy, g_theme_manual) != 0;
    pthread_mutex_lock(&g_render_mutex);
    g_theme.name[0] = '\0'; /* apply_theme_visual() skips the theme already loaded */
    pthread_mutex_unlock(&g_render_mutex);
    apply_theme_visual(copy, scheduled);
}

/* Automatic changes are visual only: never rewrite NAND or overwrite the manual choice. */
void apply_theme(const char *name) {
    if (!name) return;
    char copy[32];
    snprintf(copy, sizeof(copy), "%s", name);
    apply_theme_visual(copy, false);
    snprintf(g_theme_manual, sizeof(g_theme_manual), "%s", g_theme.name);
}

bool theme_schedule_is_night(int hour, int start, int end) {
    if (hour < 0 || hour > 23 || start < 0 || start > 23 || end < 0 || end > 23) return false;
    /* Same hours mean no night window, as with the existing key backlight. */
    return start > end ? (hour >= start || hour < end) : (hour >= start && hour < end);
}

void theme_schedule_tick(time_t now) {
    if (!g_screen_on || !g_theme_auto) return;
    struct tm local;
    if (!localtime_r(&now, &local)) return;
    const char *target = theme_schedule_is_night(local.tm_hour, g_night_start_hour, g_night_end_hour)
        ? g_theme_night : g_theme_day;
    static char unavailable[32] = "";
    if (!strcmp(target, g_theme.name) || !strcmp(target, unavailable)) return;
    /* A removed package must not cause a reload/fallback on every frame. */
    if (theme_available(target)) {
        unavailable[0] = '\0';
        apply_theme_visual(target, true);
    } else {
        snprintf(unavailable, sizeof(unavailable), "%s", target);
    }
}

/* Theme of a remote whose settings name none (first start, older settings file) */
#define DEFAULT_THEME "colourful"

void load_settings_conf(void) {
    bool theme_set = false;
    g_original_home_activities = true;
    g_home_key_activities = false;
    g_theme_auto = false;
    g_prefer_theme_icons = false;
    g_snap_rows = false;
    g_ha_group_by_area = false;
    /* Light and Dark when they are there (an older update installed them, or the plugin);
     * the firmware no longer ships them, so otherwise Colourful by day and Classic by night */
    snprintf(g_theme_day, sizeof(g_theme_day), "%s", theme_available("light") ? "light" : "colourful");
    snprintf(g_theme_night, sizeof(g_theme_night), "%s", theme_available("dark") ? "dark" : "classic");
    FILE *f = fopen(SETTINGS_CONFIG_FILE, "r");
    if (!f) {
        theme_load(DEFAULT_THEME);
        snprintf(g_theme_manual, sizeof(g_theme_manual), "%s", g_theme.name);
        return;
    }
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char key[64] = {0};
        char sval[64] = {0};
        if (sscanf(line, "%63[^=]=%63[^\n\r]", key, sval) == 2) {
            int val = atoi(sval);
            if (strcmp(key, "original_home_activities") == 0) g_original_home_activities = (val == 1);
            else if (strcmp(key, "home_key_activities") == 0) g_home_key_activities = (val == 1);
            else if (strcmp(key, "touch") == 0) g_touch_enabled = (val != 0);
            else if (strcmp(key, "physical_nav") == 0 || strcmp(key, "screen_nav_mode") == 0) {
                /* RF_NAV_KEYS_*: an older file has 1 for the old switch on */
                g_physical_nav_enabled = (val == RF_NAV_KEYS_LEGACY);
                g_nav_keys_per_activity = (val == RF_NAV_KEYS_PER_ACTIVITY);
            }
            else if (strcmp(key, "cap_buttons") == 0 || strcmp(key, "capacitive_buttons") == 0) g_cap_buttons_enabled = (val != 0);
            else if (strcmp(key, "haptic") == 0) g_haptic_ms = (val == 20 || val == 40 || val == 80) ? val : 0;
            else if (strcmp(key, "touch_sens") == 0) g_touch_sensitivity = (val >= 1 && val <= 3) ? val : 2;
            else if (strcmp(key, "gyro") == 0) g_gyro_enabled = (val != 0);
            else if (strcmp(key, "deep_standby") == 0 || strcmp(key, "deep_standby_min") == 0) {
                if (val == -1 || val == 0 || val == 15 || val == 30 || val == 60 || val == 120 || val == 240) {
                    g_deep_standby_min = val;
                }
            }
            else if (strcmp(key, "btn_backlight") == 0) g_btn_backlight_mode = (val >= 0 && val <= 2) ? val : 2;
            else if (strcmp(key, "battery_display") == 0) { if (val >= 0 && val < BATTERY_DISPLAY_COUNT) g_battery_display = val; }
            else if (strcmp(key, "clock_format") == 0) { if (val >= 0 && val < CLOCK_FORMAT_COUNT) g_clock_format = val; }
            else if (strcmp(key, "clean_wake") == 0) g_clean_wake = (val != 0);
            else if (strcmp(key, "night_start") == 0) g_night_start_hour = (val >= 0 && val <= 23) ? val : 22;
            else if (strcmp(key, "night_end") == 0) g_night_end_hour = (val >= 0 && val <= 23) ? val : 7;
            else if (strcmp(key, "timeout") == 0) g_timeout_seconds = val;
            else if (strcmp(key, "brightness") == 0) g_brightness_val = (val >= 1 && val <= 5) ? val : 2;
            else if (strcmp(key, "screen") == 0) g_screen_on = (val != 0);
            else if (strcmp(key, "confirm_act") == 0 || strcmp(key, "confirm") == 0) g_confirm_activity = (val != 0);
            else if (strcmp(key, "no_screen") == 0) g_no_screen_mode = (val != 0);
            else if (strcmp(key, "log_level") == 0) g_log_level = (val >= LOG_LEVEL_ERR && val <= LOG_LEVEL_DEBUG) ? val : LOG_LEVEL_INFO;
            else if (strcmp(key, "key_hint") == 0) g_key_hint_pending = (val != 0);
            else if (strcmp(key, "language") == 0 || strcmp(key, "lang") == 0) {
                g_language = remote_lang_from_code(sval);
            }
            else if (strcmp(key, "theme_auto") == 0) g_theme_auto = (val == 1);
            else if (strcmp(key, "prefer_theme_icons") == 0) g_prefer_theme_icons = strcmp(sval, "1") == 0;
            else if (strcmp(key, "snap_rows") == 0) g_snap_rows = strcmp(sval, "1") == 0;
            else if (strcmp(key, "ha_group_by") == 0) g_ha_group_by_area = strcmp(sval, "area") == 0;
            else if (strcmp(key, "theme_day") == 0 && strlen(sval) < sizeof(g_theme_day) && !strchr(sval, '/')) {
                snprintf(g_theme_day, sizeof(g_theme_day), "%s", sval);
            }
            else if (strcmp(key, "theme_night") == 0 && strlen(sval) < sizeof(g_theme_night) && !strchr(sval, '/')) {
                snprintf(g_theme_night, sizeof(g_theme_night), "%s", sval);
            }
            else if (strcmp(key, "theme") == 0) {
                theme_load(sval);
                theme_set = true;
            }
            else if (strcmp(key, "layout") == 0) {
                g_home_layout = strcmp(sval, "grid") == 0 ? HOME_LAYOUT_GRID
                              : strcmp(sval, "list") == 0 ? HOME_LAYOUT_LIST
                              : strcmp(sval, "carousel") == 0 ? HOME_LAYOUT_CAROUSEL : HOME_LAYOUT_THEME;
            }
            else if (strcmp(key, "order") == 0) {
                g_activity_order = strcmp(sval, "used") == 0 ? ACTIVITY_ORDER_MOST_USED : ACTIVITY_ORDER_YOURS;
            }
            else if (strcmp(key, "font_size") == 0) {
                if (strcmp(sval, "large") == 0 || val == RF_FONT_LARGE) g_font_size = RF_FONT_LARGE;
                else if (strcmp(sval, "xlarge") == 0 || val == RF_FONT_XLARGE) g_font_size = RF_FONT_XLARGE;
                else g_font_size = RF_FONT_NORMAL;
            }
            else if (strcmp(key, "row_size") == 0) {
                if (strcmp(sval, "large") == 0 || val == ROW_SIZE_LARGE) g_row_size = ROW_SIZE_LARGE;
                else if (strcmp(sval, "xlarge") == 0 || val == ROW_SIZE_XLARGE) g_row_size = ROW_SIZE_XLARGE;
                else g_row_size = ROW_SIZE_NORMAL;
            }
            else if (strcmp(key, "numpad_enabled") == 0) {
                g_numpad_enabled = (val != 0);
            }
            else if (strcmp(key, "key_ack_enabled") == 0) {
                g_key_ack_enabled = (val != 0);
            }
            else if (strcmp(key, "debug_logging") == 0 || strcmp(key, "power_debug") == 0) {
                g_debug_logging = (val != 0);
            }
            else if (strcmp(key, "slot") == 0) g_remote_slot = (val >= 1 && val <= 15) ? (uint8_t)val : 0x01;
            else if (strcmp(key, "tz") == 0) {
                expand_timezone(sval, g_timezone_str, sizeof(g_timezone_str));
                setenv("TZ", g_timezone_str, 1);
                tzset();
            }
        }
    }
    fclose(f);
    if (!theme_set) theme_load(DEFAULT_THEME);
    snprintf(g_theme_manual, sizeof(g_theme_manual), "%s", g_theme.name);
    theme_apply_font_size(g_font_size);
    /* 0 kept the screen on, and the remote awake, until the battery was empty */
    g_timeout_seconds = rf_clamp_screen_timeout(g_timeout_seconds);
    if (access("/data/debug_logging.conf", F_OK) == 0) {
        g_debug_logging = true;
        g_log_level = LOG_LEVEL_DEBUG;
    }
}

/* Saved from the main loop (a change on the remote) and from the RF thread (a settings push, a
 * time zone change): one at a time */
static pthread_mutex_t s_settings_save_lock = PTHREAD_MUTEX_INITIALIZER;

void save_settings_conf(void) {
    pthread_mutex_lock(&s_settings_save_lock);
    char buf[2048];
    int n = snprintf(buf, sizeof(buf),
        "touch=%d\n"
        "physical_nav=%d\n"
        "cap_buttons=%d\n"
        "original_home_activities=%d\n"
        "home_key_activities=%d\n"
        "haptic=%d\n"
        "touch_sens=%d\n"
        "gyro=%d\n"
        "deep_standby=%d\n"
        "btn_backlight=%d\n"
        "battery_display=%d\n"
        "clock_format=%d\n"
        "clean_wake=%d\n"
        "night_start=%d\n"
        "night_end=%d\n"
        "timeout=%d\n"
        "brightness=%d\n"
        "screen=1\n"
        "no_screen=%d\n"
        "log_level=%d\n"
        "debug_logging=%d\n"
        "power_debug=%d\n"
        "key_hint=%d\n"
        "confirm_act=%d\n"
        "slot=%d\n"
        "language=%s\n"
        "theme=%s\n"
        "theme_auto=%d\n"
        "prefer_theme_icons=%d\n"
        "snap_rows=%d\n"
        "ha_group_by=%s\n"
        "theme_day=%s\n"
        "theme_night=%s\n"
        "layout=%s\n"
        "order=%s\n"
        "font_size=%d\n"
        "row_size=%d\n"
        "numpad_enabled=%d\n"
        "key_ack_enabled=%d\n"
        "tz=%s\n",
        g_touch_enabled ? 1 : 0,
        g_physical_nav_enabled ? RF_NAV_KEYS_LEGACY : g_nav_keys_per_activity ? RF_NAV_KEYS_PER_ACTIVITY : RF_NAV_KEYS_NONE,
        g_cap_buttons_enabled ? 1 : 0,
        g_original_home_activities ? 1 : 0,
        g_home_key_activities ? 1 : 0,
        g_haptic_ms,
        g_touch_sensitivity,
        g_gyro_enabled ? 1 : 0,
        g_deep_standby_min,
        g_btn_backlight_mode,
        g_battery_display,
        g_clock_format,
        g_clean_wake ? 1 : 0,
        g_night_start_hour,
        g_night_end_hour,
        g_timeout_seconds,
        g_brightness_val,
        g_no_screen_mode ? 1 : 0,
        g_log_level,
        g_debug_logging ? 1 : 0,
        g_debug_logging ? 1 : 0,
        g_key_hint_pending ? 1 : 0,
        g_confirm_activity ? 1 : 0,
        g_remote_slot,
        remote_lang_code(g_language),
        g_theme_manual,
        g_theme_auto ? 1 : 0,
        g_prefer_theme_icons ? 1 : 0,
        g_snap_rows ? 1 : 0,
        g_ha_group_by_area ? "area" : "domain",
        g_theme_day,
        g_theme_night,
        g_home_layout == HOME_LAYOUT_GRID ? "grid" : g_home_layout == HOME_LAYOUT_LIST ? "list"
                                 : g_home_layout == HOME_LAYOUT_CAROUSEL ? "carousel" : "theme",
        g_activity_order == ACTIVITY_ORDER_MOST_USED ? "used" : "yours",
        g_font_size,
        g_row_size,
        g_numpad_enabled ? 1 : 0,
        g_key_ack_enabled ? 1 : 0,
        g_timezone_str);

    if (n > 0 && n < (int)sizeof(buf)) {
        char cur[2048] = {0};
        FILE *rf = fopen(SETTINGS_CONFIG_FILE, "r");
        if (rf) {
            size_t rd = fread(cur, 1, sizeof(cur) - 1, rf);
            cur[rd] = '\0';
            fclose(rf);
        }
        if (strcmp(cur, buf) != 0) {
            write_file_safely(SETTINGS_CONFIG_FILE, buf, (size_t)n);
        }
    }

    if (g_debug_logging) {
        if (access("/data/debug_logging.conf", F_OK) != 0) {
            FILE *df = fopen("/data/debug_logging.conf", "w");
            if (df) { fprintf(df, "1\n"); fclose(df); }
        }
    } else {
        unlink("/data/debug_logging.conf");
    }
    pthread_mutex_unlock(&s_settings_save_lock);

    g_settings_dirty = true;
    if (g_rf_link_connected) {
        send_remote_config_backup_rf();
    }
}

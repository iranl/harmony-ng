/* The page of a HomeAssistant device as a config push sends it to a remote
 * (docs/HARMONY_RF_PROTOCOL.md 5.3): each command's kind, state field, label and options. The
 * push (rf_config_push.c) sends it; the values a remote sends and the states it gets (rf_ha.c)
 * read it again to know whether the remote still holds this page. */
#ifndef RF_HA_PAGE_H
#define RF_HA_PAGE_H

#include <stdint.h>
#include "rf_proto.h"
#include "rf_state.h"
#include "cJSON.h"

#define RF_HA_OPTIONS_MAX 16     /* options of a select (docs/API.md 12.2) */
#define RF_HA_PAGE_ENTRIES_MAX 255 /* the commands a push sends of one device */

/* What a push to one remote leaves out of RF_MSG_HA_TEXT to stay in RF_HA_TEXT_FRAMES_MAX */
typedef struct {
    int with_label, with_area;
    int climate;                      /* the remote knows a thermostat (RF_CAP9_HA_CLIMATE) */
    int with_range;                   /* it gets each slider's RF_HA_TEXT_RANGE; without, those are not sendable */
    int selects;                      /* the first selects, in the order of the push, keep their options */
    int first_select[RF_MAX_DEVICES]; /* by index in the push's device list: the selects before the device's */
} rf_ha_plan_t;

/* One command of the page. All pointers are into the device, or the slot's map. */
typedef struct {
    const cJSON *cmd;    /* the device's command it sends; NULL for an entry of screen_buttons that names another */
    const char *label;   /* NULL for none */
    const cJSON *item;   /* the entry itself: of the page's screen_buttons, else the command */
    uint8_t kind;        /* RF_HA_KIND_* as sent */
    uint8_t field;       /* RF_HA_FIELD_* as sent */
} rf_ha_entry_t;

typedef struct {
    const cJSON *dev;
    const char *dev_id;
    const cJSON *input;  /* the device's input select, NULL for none */
    const cJSON *item;   /* the next entry */
    int from_sbtns;
    int idx;             /* the index of the entry rf_ha_page_next() gave last */
    int select;          /* selects seen in the push so far */
    const rf_ha_plan_t *plan;
} rf_ha_iter_t;

/* devs, ids: the push's device list (rf_push_devices()), the HomeAssistant ones from plain_count
 * on; order: the remote's order of the first lim positions; caps9: the remote's RF_CAP9_*. Call
 * with g_map_lock held. */
void rf_ha_plan_make(const cJSON *map, const cJSON *const *devs, char ids[][32], int plain_count,
                     const uint8_t *order, int lim, uint8_t caps9, rf_ha_plan_t *plan);

/* The entries of a device's page, in order; first_select: plan->first_select of the device. Call
 * with g_map_lock held; plan must outlive the iterator. */
void rf_ha_page_begin(rf_ha_iter_t *it, const cJSON *map, const cJSON *dev, const char *dev_id,
                      int first_select, const rf_ha_plan_t *plan);
int rf_ha_page_next(rf_ha_iter_t *it, rf_ha_entry_t *e);
/* The checksum of the page: what a value's command index and an option index depend on */
uint32_t rf_ha_page_sum(const cJSON *map, const cJSON *dev, const char *dev_id, int first_select,
                        const rf_ha_plan_t *plan);

/* A select's option at index i, NULL for none */
const char *rf_ha_option(const cJSON *cmd, int i);
/* The text of RF_HA_TEXT_RANGE for a slider with a range and a step (docs/API.md 12.2): 1, 0 for
 * any other command */
#define RF_HA_RANGE_TEXT_MAX 64
int rf_ha_range_text(const cJSON *cmd, char *buf, size_t size);
/* RF_MSG_HA_TEXT frames a text takes */
int rf_ha_text_frames(const char *txt);
/* Whether RF_MSG_DEVICE_CMD_CHUNK (22 bytes) cannot carry the label whole */
int rf_ha_label_is_long(const char *label);

/* The page a push to slot would send for the device now. Returns 1 with g_map_lock and the
 * device list's lock held until rf_ha_page_close(), 0 with neither when the remote does not get
 * the device. */
typedef struct {
    rf_ha_plan_t plan;
    rf_ha_iter_t it;     /* begun */
    int current;         /* the remote holds this page: its last push sent the same */
} rf_ha_page_t;
int rf_ha_page_open(uint8_t slot, const char *dev_id, rf_ha_page_t *pg);
void rf_ha_page_close(void);

/* The range in kelvin of the device's white slider (docs/API.md 12.2, `range`), the warmest first;
 * 0, 0 for none. Takes the device list's lock. */
void rf_ha_white_range(const char *dev_id, uint16_t kelvin[2]);
/* Whether the device has a slider with a range and a step. Takes the device list's lock. */
bool rf_ha_has_range(const char *dev_id);

#endif

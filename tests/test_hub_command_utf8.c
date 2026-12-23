#define main unused_hub_main
#include "../payload/source/rf_main.c"
#undef main
#include <assert.h>
int g_log_level = 0;
static cJSON *cache;
static int delivered;
static char received[128];
cJSON *__wrap_rf_get_devices_cache(void) { return cache; }
void __wrap_rf_devices_cache_lock(void) {}
void __wrap_rf_devices_cache_unlock(void) {}
int __wrap_get_remote_device_screen_button_ref(uint8_t slot, const char *dev, int idx, const char *prefix,
        char *out_dev, size_t dev_len, char *out_cmd, size_t cmd_len,
        char *out_id, size_t id_len, char *out_transport, size_t transport_len,
        char *out_plugin, size_t plugin_len, char *out_value, size_t value_len) {
    (void)slot; (void)dev; (void)idx; (void)prefix;
    (void)out_dev; (void)dev_len; (void)out_cmd; (void)cmd_len;
    (void)out_id; (void)id_len; (void)out_transport; (void)transport_len;
    (void)out_plugin; (void)plugin_len; (void)out_value; (void)value_len;
    return -1; /* No custom screen-button map: use the device command catalog. */
}
static int taps;
void __wrap_enqueue_remote_device_cmd_action(uint8_t slot, const char *dev, const char *cmd,
        const char *id, const char *transport, const char *plugin, const char *value, const char *action, int screen_btn) {
    (void)screen_btn;
    (void)id; (void)transport; (void)plugin; (void)value;
    assert(slot == 1);
    assert(!strcmp(dev,"18")); snprintf(received,sizeof(received),"%s",cmd); delivered++;
    if (!strcmp(action,"tap")) taps++;
}
int main(int argc, char **argv) {
    assert(argc==2);
    const char *names[]={"מאור_כניסה","EntryLight","אבגדהוזחטיכלמנסעפצקרשת","Aאבגדהוזחטיכלמנסעפצקרשת","1234567890123456789😀suffix","12345678901234567890€suffix"};
    cache=cJSON_CreateObject(); cJSON *devs=cJSON_AddArrayToObject(cache,"devices");
    cJSON *dev=cJSON_CreateObject(); cJSON_AddItemToArray(devs,dev);
    cJSON_AddStringToObject(dev,"id","18"); cJSON *cmds=cJSON_AddArrayToObject(dev,"commands");
    for(int i=0;i<6;i++)cJSON_AddItemToArray(cmds,cJSON_CreateString(names[i]));
    FILE *f=fopen(argv[1],"rb"); assert(f); uint8_t payload[25];
    for(int i=0;i<6;i++) {
        assert(fread(payload,1,25,f)==25);
        enqueue_browsed_device_cmd(1, payload, 0);
        assert(delivered==i+1 && !strcmp(received,names[i]));
    }
    fclose(f);
    memset(payload,0,sizeof(payload)); memcpy(payload,"18",2);
    memcpy(payload+5,"        _          ",19);
    enqueue_browsed_device_cmd(1, payload, 0); assert(delivered==7 && !strcmp(received,names[0]));
    assert(taps==7); /* no hold flags: every frame is a single tap */
    cJSON_Delete(cache);
    puts("PASS: unmodified Hub resolver accepts actual remote frames and dispatches full original commands; legacy ASCII-blanked prefixes remain compatible");
}

/* Inspect the real queue before a hardware worker can consume the event. */
#include "../payload/source/rf_keymap.c"
#include <assert.h>
uint64_t get_monotonic_ms(void) { return 10000; }
void check_device_queue(const char *name) {
    assert(g_rf_q_tail != g_rf_q_head);
    const rf_event_t *e=&g_rf_queue[g_rf_q_tail];
    assert(e->kind==RF_EV_DEVICE_CMD && e->slot==1 && !strcmp(e->param1,"4"));
    assert(!strcmp(e->param2,name));
    g_rf_q_tail=(g_rf_q_tail+1)%RF_QUEUE_SIZE;
    assert(g_rf_q_tail==g_rf_q_head);
}

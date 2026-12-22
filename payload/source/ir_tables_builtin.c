/* The compiled IR protocol table for hub_rf, which packs it for the screen remotes (ir_tables.h).
 * hub_daemon has its own copy in ir_encoder.c. */
#include "ir_tables.h"
#include "ir_protocols_gen.h"

static const ir_tables_t s_builtin = IR_TABLES_FROM_GEN;

const ir_tables_t *ir_tables_builtin(void) {
    return &s_builtin;
}

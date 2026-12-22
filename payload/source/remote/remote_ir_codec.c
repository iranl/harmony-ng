/* The Hub's IR encoder and protocol table loader, built into remote_ui (plan-remote-ir.md). The
 * remote holds no protocol table of its own: the Hub sends it (RF_BLOB_KIND_IR_PROTOCOLS, about 65 KB)
 * and remote_ir.c loads it with ir_tables_load() and ir_encoder_set_tables(). Without one only
 * Pronto and learned raw codes encode. One unity file, so the remote's build (remote/\*.c) and
 * its tests need no new source paths. */
#define IR_TABLES_NO_BUILTIN
#include "../ir_encoder.c"
#include "../ir_tables.c"

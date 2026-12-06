#ifndef REMOTE_LOCAL_IR_H
#define REMOTE_LOCAL_IR_H

#include <stdbool.h>

/* True when this device owns the command locally, including on send failure. */
bool local_ir_device_command(const char *device_id, const char *command);

#endif

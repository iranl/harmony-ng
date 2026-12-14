#pragma once
#include <stdint.h>

// Borrowed, NUL-terminated UTF-8 JSON. Release a non-null result with free().
char * _Nullable hng_render_map(const char * _Nonnull input);
// Returns 0 when no safe slot can be selected.
int32_t hng_radio_slot(const char * _Nonnull input);

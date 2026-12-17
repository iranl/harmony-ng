/* No evdev in WASM. Only satisfy unused kernel probes in remote_input.c. */
#define KEY_MAX 767
#define EVIOCGKEY(n) 0
#define EVIOCGNAME(n) 0

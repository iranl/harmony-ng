/* For tests/run_cppcheck.sh only: BTstack is downloaded by build/build_btstack.sh, so its headers
 * are not in the repository. Without this type cppcheck takes every address for a plain value and
 * reports it as uninitialised where a function fills it. */
#include <stdint.h>
typedef uint8_t bd_addr_t[6];

/*
 * Waits with a deadline for the C tests, instead of usleep() and then reading what another
 * thread stored. CLOCK_MONOTONIC; the condition is checked every WAIT_UNTIL_STEP_US (2 ms) and
 * once more at the deadline. Header only: #include "wait_until.h" (GCC and Clang).
 *
 *   WAIT_UNTIL(cond, deadline_ms)
 *       1 as soon as the expression cond is true, 0 when it is still false after deadline_ms:
 *       if (!WAIT_UNTIL(g_calls >= 2, 3000)) ...
 *   WAIT_STABLE(expr, quiet_ms, deadline_ms)
 *       the value of expr (as long long) once it has not changed for quiet_ms, or its value at
 *       the deadline: int n = (int)WAIT_STABLE(s_count, 100, 3000);
 *   wait_until(fn, arg, deadline_ms)
 *       the same as WAIT_UNTIL with a callback: bool fn(void *arg).
 *   wait_until_now_ms()
 *       CLOCK_MONOTONIC in ms.
 *
 * Reads of a variable another thread writes: make it volatile or _Atomic in the test (or read it
 * under the test's lock inside a callback), so the compiler reads it again at every check.
 * The Python tests have the same in tests/wait_helpers.py.
 */
#ifndef TESTS_WAIT_UNTIL_H
#define TESTS_WAIT_UNTIL_H

#include <stdbool.h>
#include <time.h>
#include <unistd.h>

#ifndef WAIT_UNTIL_STEP_US
#define WAIT_UNTIL_STEP_US 2000
#endif

static inline long long wait_until_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

#define WAIT_UNTIL(cond, deadline_ms) __extension__({                                  \
    long long wu_end_ = wait_until_now_ms() + (long long)(deadline_ms);               \
    int wu_ok_;                                                                       \
    while (!(wu_ok_ = !!(cond)) && wait_until_now_ms() < wu_end_)                     \
        usleep(WAIT_UNTIL_STEP_US);                                                   \
    wu_ok_;                                                                           \
})

#define WAIT_STABLE(expr, quiet_ms, deadline_ms) __extension__({                       \
    long long ws_now_ = wait_until_now_ms();                                          \
    long long ws_end_ = ws_now_ + (long long)(deadline_ms);                           \
    long long ws_val_ = (long long)(expr);                                            \
    long long ws_since_ = ws_now_;                                                    \
    while ((ws_now_ = wait_until_now_ms()) < ws_end_ && ws_now_ - ws_since_ < (long long)(quiet_ms)) { \
        usleep(WAIT_UNTIL_STEP_US);                                                   \
        long long ws_new_ = (long long)(expr);                                        \
        if (ws_new_ != ws_val_) {                                                     \
            ws_val_ = ws_new_;                                                        \
            ws_since_ = wait_until_now_ms();                                          \
        }                                                                             \
    }                                                                                 \
    ws_val_;                                                                          \
})

static inline bool wait_until(bool (*fn)(void *), void *arg, int deadline_ms) {
    long long end = wait_until_now_ms() + deadline_ms;
    bool ok;
    while (!(ok = fn(arg)) && wait_until_now_ms() < end) usleep(WAIT_UNTIL_STEP_US);
    return ok;
}

#endif

/* Real locks for libc's internal mutexes in static uClibc-ng 1.0.24 builds.
 *
 * The Bootlin 2017.05 toolchains ship uClibc-ng 1.0.24 with libpthread merged into libc.a.
 * libc.a defines __pthread_mutex_lock and friends twice, both weak: as no-op stubs in
 * __uClibc_main.o and as the real functions in pthread_mutex_lock.o. A static link keeps
 * the first one it sees, the stub, so malloc, free, stdio and the time functions run
 * without locks and threads corrupt the heap (malloc then aborts or crashes). These
 * strong definitions take precedence over both and route libc to the real mutexes.
 *
 * uClibc-ng 1.0.59 (Bootlin 2026.08-1) defines strong __pthread_mutex_* symbols in
 * libc.a, so this workaround is restricted to uClibc-ng <= 1.0.24. */
#include <pthread.h> /* defines __UCLIBC__ and __UCLIBC_SUBLEVEL__ through features.h */

#if defined(__UCLIBC__) && (__UCLIBC_MAJOR__ == 1 && __UCLIBC_MINOR__ == 0 && __UCLIBC_SUBLEVEL__ <= 24)
int __pthread_mutex_lock(pthread_mutex_t *m) { return pthread_mutex_lock(m); }
int __pthread_mutex_unlock(pthread_mutex_t *m) { return pthread_mutex_unlock(m); }
int __pthread_mutex_trylock(pthread_mutex_t *m) { return pthread_mutex_trylock(m); }
int __pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) { return pthread_mutex_init(m, a); }
#endif

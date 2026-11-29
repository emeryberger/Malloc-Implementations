/*
 * Stand-in for OpenBSD's libc "thread_private.h", covering only what
 * malloc.c uses: the malloc mutexes.
 *
 * OpenBSD's libc locks these through its thread callbacks, so that malloc
 * itself never allocates while taking a lock.  ottomalloc is not the
 * system allocator: pthread may allocate with the system malloc, which
 * never re-enters us.  Plain pthread mutexes are therefore safe here.
 */
#ifndef OTTO_THREAD_PRIVATE_H
#define OTTO_THREAD_PRIVATE_H

#include <pthread.h>

#define _MALLOC_MUTEXES		32

extern pthread_mutex_t otto_mutexes[_MALLOC_MUTEXES];

#define _MALLOC_LOCK(n)		((void)pthread_mutex_lock(&otto_mutexes[(n)]))
#define _MALLOC_UNLOCK(n)	((void)pthread_mutex_unlock(&otto_mutexes[(n)]))

#endif /* OTTO_THREAD_PRIVATE_H */

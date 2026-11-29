/*
 * Stand-in for OpenBSD's libc "thread_private.h", covering only what
 * malloc.c uses: the malloc mutexes.
 *
 * OpenBSD's libc locks these through its thread callbacks, so that malloc
 * itself never allocates while taking a lock.  ottomalloc is not the
 * system allocator: pthread may allocate with the system malloc, which
 * never re-enters us.  Plain pthread mutexes are therefore safe here.
 *
 * The lock functions (in ottomalloc.c) also remember which pool locks the
 * calling thread holds, so that re-entering malloc on the same thread
 * (from a signal handler, say) aborts with "recursive call" instead of
 * deadlocking on a lock it already holds: OTTO FIX (#8).
 */
#ifndef OTTO_THREAD_PRIVATE_H
#define OTTO_THREAD_PRIVATE_H

#include <pthread.h>

#define _MALLOC_MUTEXES		32

extern pthread_mutex_t otto_mutexes[_MALLOC_MUTEXES];

void	otto_malloc_lock(int);
void	otto_malloc_unlock(int);

#define _MALLOC_LOCK(n)		otto_malloc_lock(n)
#define _MALLOC_UNLOCK(n)	otto_malloc_unlock(n)

#endif /* OTTO_THREAD_PRIVATE_H */

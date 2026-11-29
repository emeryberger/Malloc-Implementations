/*
 * ottomalloc: OpenBSD malloc(3), packaged as a library that lives alongside
 * the system allocator instead of replacing it.  Every function behaves like
 * its OpenBSD namesake without the otto_ prefix; see malloc(3) on OpenBSD.
 *
 * Options are read, in order, from the first line of /etc/ottomalloc.conf,
 * the OTTO_MALLOC_OPTIONS environment variable (ignored in set-user-ID and
 * set-group-ID programs) and the otto_malloc_options global.  The option
 * letters are the ones OpenBSD's malloc(3) documents.  Every detected error
 * is fatal: the library prints a diagnostic and calls abort(3).
 */
#ifndef OTTOMALLOC_H
#define OTTOMALLOC_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void	*otto_malloc(size_t);
void	*otto_calloc(size_t, size_t);
void	*otto_realloc(void *, size_t);
void	 otto_free(void *);

void	*otto_malloc_conceal(size_t);
void	*otto_calloc_conceal(size_t, size_t);
void	 otto_freezero(void *, size_t);
void	*otto_recallocarray(void *, size_t, size_t, size_t);
int	 otto_posix_memalign(void **, size_t, size_t);
void	*otto_aligned_alloc(size_t, size_t);

/*
 * Not part of OpenBSD's API.  Returns how many bytes starting at p may be
 * used: the requested size when chunk canaries ('C') are on, otherwise the
 * size of the slot backing the allocation.  Returns 0 for NULL and for
 * malloc(0); aborts on a pointer that is not a live allocation.
 * otto_getsize() is the same function under the name Heap-Layers expects.
 */
size_t	 otto_malloc_usable_size(void *);
size_t	 otto_getsize(void *);

/* Compile-time options; define this in your program to set defaults. */
extern const char *const otto_malloc_options;

#ifdef __cplusplus
}
#endif

#endif /* OTTOMALLOC_H */

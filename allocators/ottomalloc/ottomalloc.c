/*
 * Copyright (c) 2026 The ottomalloc authors
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * ottomalloc: OpenBSD's malloc.c, unmodified, built as a library that
 * exports otto_malloc() and friends next to the system allocator.
 *
 * This file is the whole translation unit:
 *   1. include every system header malloc.c needs, then
 *   2. supply the OpenBSD-only pieces it expects (shims below), then
 *   3. rename its public functions to otto_*, then
 *   4. #include "openbsd/malloc.c" as is, then
 *   5. add the glue: locks, fork handling, options file, usable_size.
 * To update, replace openbsd/malloc.c with a newer upstream copy and run
 * "make test".
 */

#if defined(__linux__) || defined(__CYGWIN__)
#define _GNU_SOURCE		/* MAP_FIXED_NOREPLACE, explicit_bzero ... */
#endif

#define MALLOC_SMALL		/* no MALLOC_STATS: needs OpenBSD's RBT_*, utrace */

#include <sys/types.h>
#include <sys/param.h>
#include <sys/queue.h>
#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/auxv.h>
#endif

/* ------------------------------------------------------------------ */
/* Shims for what OpenBSD's libc provides                             */
/* ------------------------------------------------------------------ */

#if defined(__GLIBC__) && \
    (__GLIBC__ < 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 36))
#error "ottomalloc needs arc4random(3) from libc (glibc 2.36 or later)"
#endif

/*
 * The page size malloc.c is compiled for.  It must EQUAL the running
 * kernel's: malloc.c finds a chunk's page by masking the pointer, and mmap
 * only aligns to the real page size.  The Makefile passes the build
 * machine's value; these defaults are the common case per architecture
 * for builds that don't.  otto_init() refuses to run on a mismatch.
 */
#ifndef OTTO_PAGE_SHIFT
#if defined(__APPLE__) && defined(__aarch64__)
#define OTTO_PAGE_SHIFT		14
#elif defined(__CYGWIN__)
#define OTTO_PAGE_SHIFT		16	/* Windows allocation granularity */
#elif defined(__sparc64__) || defined(__sparc__) || defined(__alpha__)
#define OTTO_PAGE_SHIFT		13
#elif defined(__powerpc64__) && defined(__linux__)
#define OTTO_PAGE_SHIFT		16
#elif defined(__loongarch__)
#define OTTO_PAGE_SHIFT		14
#else	/* x86, aarch64 (4K kernels), arm, riscv, mips, powerpc */
#define OTTO_PAGE_SHIFT		12
#endif
#endif
/* chunk sizes are kept in u_short, so chunks (half a page) must fit */
#if OTTO_PAGE_SHIFT < 12 || OTTO_PAGE_SHIFT > 16
#error "OTTO_PAGE_SHIFT must be between 12 and 16"
#endif
#define _MAX_PAGE_SHIFT		OTTO_PAGE_SHIFT

/* <machine/param.h> on OpenBSD: round up to the ABI's basic alignment. */
#ifndef _ALIGN
#define _ALIGNBYTES		(sizeof(long) - 1)
#define _ALIGN(p)		(((unsigned long)(p) + _ALIGNBYTES) & \
				    ~_ALIGNBYTES)
#endif

#ifndef __dead
#define __dead			__attribute__((__noreturn__))
#endif

/* Symbol-binding macros of OpenBSD's libc; meaningless here. */
#define DEF_STRONG(x)
#define DEF_WEAK(x)
#define PROTO_NORMAL(x)

/* mimmutable(2) is OpenBSD-only; the mappings simply stay mutable. */
#define mimmutable(addr, len)	((void)(addr), (void)(len), 0)

/* Program name for diagnostics. */
static const char *
otto_progname(void)
{
#if defined(__linux__) || defined(__CYGWIN__)
	return program_invocation_short_name;
#else
	return getprogname();
#endif
}
#define __progname		otto_progname()

/* issetugid(2): Linux has no such call; the kernel reports it via auxv. */
#if defined(__linux__) && !defined(OTTO_HAVE_ISSETUGID)
#define issetugid()		(getauxval(AT_SECURE) != 0)
#endif

#if defined(__APPLE__)
static void
otto_explicit_bzero(void *p, size_t n)
{
	volatile unsigned char *v = p;

	while (n--)
		*v++ = 0;
}
#define explicit_bzero		otto_explicit_bzero
#elif defined(__NetBSD__)
#define explicit_bzero(p, n)	((void)explicit_memset((p), 0, (n)))
#endif

/*
 * MAP_CONCEAL marks the "conceal" pool (malloc_conceal()): keep it out of
 * core dumps.  malloc.c also uses a non-zero mmap_flag to recognise that
 * pool (it always clears memory freed there), so the replacement must be a
 * non-zero flag that is harmless for anonymous mappings.
 */
#if defined(MAP_CONCEAL)
/* native */
#elif defined(MAP_NOCORE)		/* FreeBSD, DragonFly */
#define MAP_CONCEAL		MAP_NOCORE
#elif defined(__linux__)
/* No dump-exclusion mmap flag; MAP_NONBLOCK is ignored without MAP_POPULATE. */
#define MAP_CONCEAL		MAP_NONBLOCK
#elif defined(__APPLE__)
#define MAP_CONCEAL		MAP_NOCACHE	/* a hint only */
#elif defined(__CYGWIN__)
#define MAP_CONCEAL		MAP_NORESERVE
#elif defined(OTTO_MAP_CONCEAL)
#define MAP_CONCEAL		OTTO_MAP_CONCEAL
#else
#error "define OTTO_MAP_CONCEAL: a harmless non-zero mmap(2) flag"
#endif

/*
 * __MAP_NOREPLACE: realloc() grows a large block in place with
 * mmap(hint, MAP_FIXED | __MAP_NOREPLACE), which must fail rather than
 * replace whatever is already mapped at hint.
 *   FreeBSD: MAP_FIXED | MAP_EXCL has exactly that meaning.
 *   Linux:   MAP_FIXED_NOREPLACE (4.17+).  Older kernels ignore the flag
 *            and would honour plain MAP_FIXED, so MAP_FIXED stays off until
 *            otto_init() has seen the kernel refuse to replace a mapping.
 *   Others:  no such flag; MAP_FIXED is dropped, turning the call into a
 *            hint that malloc.c already handles when the kernel ignores it.
 * malloc.c uses MAP_FIXED nowhere else.
 */
#if defined(MAP_EXCL)
#define __MAP_NOREPLACE		MAP_EXCL
#else
static const int otto_real_map_fixed = MAP_FIXED;
static int otto_map_fixed;		/* 0 until proven safe */
#undef MAP_FIXED
#define MAP_FIXED		otto_map_fixed
#if defined(MAP_FIXED_NOREPLACE)
#define __MAP_NOREPLACE		MAP_FIXED_NOREPLACE
#else
#define __MAP_NOREPLACE		0
#endif
#endif

/* Options: OTTO_MALLOC_OPTIONS, so that MALLOC_OPTIONS stays the system's. */
static char *
otto_getenv(const char *name)
{
	if (strcmp(name, "MALLOC_OPTIONS") == 0)
		name = "OTTO_MALLOC_OPTIONS";
	return getenv(name);
}
#define getenv(name)		otto_getenv(name)

/* ------------------------------------------------------------------ */
/* Public names                                                       */
/* ------------------------------------------------------------------ */

#pragma GCC visibility push(default)
#include "ottomalloc.h"
#pragma GCC visibility pop

#define malloc			otto_malloc
#define calloc			otto_calloc
#define realloc			otto_realloc
#define free			otto_free
#define malloc_conceal		otto_malloc_conceal
#define calloc_conceal		otto_calloc_conceal
#define freezero		otto_freezero
#define recallocarray		otto_recallocarray
#define posix_memalign		otto_posix_memalign
#define aligned_alloc		otto_aligned_alloc
#define malloc_options		otto_malloc_options
#define malloc_dump		otto_malloc_dump
#define _malloc_init		otto_malloc_init_pools

void	_malloc_init(int);

/* ------------------------------------------------------------------ */

#include "openbsd/malloc.c"

/* ------------------------------------------------------------------ */
/* Glue                                                               */
/* ------------------------------------------------------------------ */

pthread_mutex_t otto_mutexes[_MALLOC_MUTEXES] = {
	[0 ... _MALLOC_MUTEXES - 1] = PTHREAD_MUTEX_INITIALIZER
};

struct otto_tib *
otto_tib_get(void)
{
	static atomic_uint next_tid;
	static _Thread_local struct otto_tib tib;

	if (tib.tib_tid == 0)
		tib.tib_tid = atomic_fetch_add(&next_tid, 1) + 1;
	return &tib;
}

#ifndef OTTO_MALLOC_CONF
#define OTTO_MALLOC_CONF	"/etc/ottomalloc.conf"
#endif

/*
 * sysctl(vm.malloc_conf) replacement: the first line of OTTO_MALLOC_CONF,
 * truncated to fit.  Returns 0 on success, -1 if there is no such file.
 */
int
otto_read_conf(char *buf, size_t *lenp)
{
	ssize_t n;
	int fd;

	if (*lenp == 0)
		return -1;
	fd = open(OTTO_MALLOC_CONF, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	do
		n = read(fd, buf, *lenp - 1);
	while (n < 0 && errno == EINTR);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	buf[strcspn(buf, "\r\n")] = '\0';
	*lenp = strlen(buf) + 1;
	return 0;
}

/*
 * fork(2): take every malloc lock so the child never inherits one held by
 * a thread that does not exist there.  malloc.c never holds two pool locks
 * at once, so taking them all in order cannot deadlock.
 */
static void
otto_atfork_prepare(void)
{
	int i;

	for (i = 0; i < _MALLOC_MUTEXES; i++)
		_MALLOC_LOCK(i);
}

static void
otto_atfork_release(void)
{
	int i;

	for (i = _MALLOC_MUTEXES - 1; i >= 0; i--)
		_MALLOC_UNLOCK(i);
}

#if !defined(MAP_EXCL) && defined(MAP_FIXED_NOREPLACE)
/* Does this kernel refuse MAP_FIXED | MAP_FIXED_NOREPLACE over a mapping? */
static int
otto_noreplace_works(void)
{
	size_t pg = MALLOC_PAGESIZE;
	char *p, *q;
	int ok;

	p = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE,
	    -1, 0);
	if (p == MAP_FAILED)
		return 0;
	p[pg] = 1;
	q = mmap(p + pg, pg, PROT_READ | PROT_WRITE,
	    MAP_ANON | MAP_PRIVATE | otto_real_map_fixed | MAP_FIXED_NOREPLACE,
	    -1, 0);
	ok = q == MAP_FAILED && errno == EEXIST && p[pg] == 1;
	if (q != MAP_FAILED && q != p + pg)
		munmap(q, pg);
	munmap(p, 2 * pg);
	return ok;
}
#endif

__attribute__((constructor))
static void
otto_init(void)
{
	int saved_errno = errno;
	long pg = sysconf(_SC_PAGESIZE);

	if (pg <= 0 || (unsigned long)pg != MALLOC_PAGESIZE) {
		dprintf(STDERR_FILENO, "%s: ottomalloc was built for %lu-byte "
		    "pages but this system uses %ld-byte pages; rebuild with "
		    "OTTO_PAGE_SHIFT set to match\n",
		    __progname, (unsigned long)MALLOC_PAGESIZE, pg);
		abort();
	}
#if !defined(MAP_EXCL) && defined(MAP_FIXED_NOREPLACE)
	if (otto_noreplace_works())
		otto_map_fixed = otto_real_map_fixed;
#endif
	pthread_atfork(otto_atfork_prepare, otto_atfork_release,
	    otto_atfork_release);
	/* Multi-pool mode from the start: OpenBSD switches when libpthread
	 * starts its first thread; here we cannot tell, so always. */
	_malloc_init(1);
	errno = saved_errno;
}

/*
 * malloc_usable_size(): not in OpenBSD's API (removed upstream), kept for
 * existing ottomalloc users.  Validates p like free() does.  With chunk
 * canaries the bytes after the request are canary, so only the requested
 * size is usable.
 */
size_t
otto_malloc_usable_size(void *p)
{
	struct dir_info *d, *pool;
	struct region_info *r;
	struct chunk_info *info;
	const char *saved_function = NULL;
	uint32_t chunknum;
	size_t sz, ret;
	u_int i;
	int saved_errno = errno;

	if (p == NULL)
		return 0;
	d = getpool();
	if (d == NULL)
		wrterror(d, "malloc_usable_size() called before allocation");
	_MALLOC_LOCK(d->mutex);
	d->func = "malloc_usable_size";
	if (d->active++) {
		malloc_recurse(d);
		return 0;
	}
	r = findpool(p, d, &pool, &saved_function);
	REALSIZE(sz, r);
	if (sz <= MALLOC_MAXCHUNK) {
		info = (struct chunk_info *)r->size;
		if (B2SIZE(info->bucket) != sz)
			wrterror(pool, "internal struct corrupt");
		chunknum = find_chunknum(pool, info, p, 0);
		for (i = 0; i <= MALLOC_DELAYED_CHUNK_MASK; i++)
			if (pool->delayed_chunks[i] == p)
				wrterror(pool, "pointer already freed %p", p);
		if (sz == 0)
			ret = 0;
		else if (mopts.chunk_canaries)
			ret = info->bits[info->offset + chunknum];
		else
			ret = sz;
	} else {
		if (sz < mopts.malloc_guard)
			wrterror(pool, "guard size");
		if (!MALLOC_MOVE_COND(sz)) {
			if (r->p != p)
				wrterror(pool, "bogus pointer %p", p);
			ret = mopts.chunk_canaries ? sz - mopts.malloc_guard :
			    PAGEROUND(sz) - mopts.malloc_guard;
		} else {
			if (p != MALLOC_MOVE(r->p, sz))
				wrterror(pool, "bogus moved pointer %p", p);
			ret = mopts.chunk_canaries ? sz - mopts.malloc_guard :
			    (size_t)((char *)r->p + MALLOC_PAGESIZE - (char *)p);
		}
	}
	if (d != pool) {
		pool->func = saved_function;
		d = pool;
	}
	d->active--;
	_MALLOC_UNLOCK(d->mutex);
	errno = saved_errno;
	return ret;
}

size_t
otto_getsize(void *p)
{
	return otto_malloc_usable_size(p);
}

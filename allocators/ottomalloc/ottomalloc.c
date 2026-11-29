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
#include <sys/stat.h>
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
/*
 * OTTO FIX (#3): Linux has no dump-exclusion mmap flag, but has
 * madvise(MADV_DONTDUMP).  MAP_CONCEAL is a private bit that otto_mmap()
 * strips before calling mmap(2) and turns into that madvise.
 */
#define OTTO_CONCEAL_BY_MADVISE
#define MAP_CONCEAL		0x40000000
#if (MAP_CONCEAL & (MAP_SHARED | MAP_PRIVATE | MAP_FIXED | MAP_ANON | \
    MAP_NORESERVE | MAP_FIXED_NOREPLACE))
#error "MAP_CONCEAL collides with a real mmap flag"
#endif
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
 * mmap(2) wrapper; on Linux it also implements MAP_CONCEAL (OTTO FIX #3).
 */
static void *
otto_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	void *p;

#if defined(OTTO_CONCEAL_BY_MADVISE)
	p = mmap(addr, len, prot, flags & ~MAP_CONCEAL, fd, off);
	if (p != MAP_FAILED && (flags & MAP_CONCEAL) &&
	    madvise(p, len, MADV_DONTDUMP) != 0) {
		munmap(p, len);
		return MAP_FAILED;
	}
#else
	p = mmap(addr, len, prot, flags, fd, off);
#endif
	return p;
}
#define mmap			otto_mmap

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

/*
 * Upstream's entry points become otto_up_*; the exported otto_* functions
 * (after the #include) set the pools up on first use, then call them.
 */
#define malloc			otto_up_malloc
#define calloc			otto_up_calloc
#define realloc			otto_up_realloc
#define free			otto_up_free
#define malloc_conceal		otto_up_malloc_conceal
#define calloc_conceal		otto_up_calloc_conceal
#define freezero		otto_up_freezero
#define recallocarray		otto_up_recallocarray
#define posix_memalign		otto_up_posix_memalign
#define aligned_alloc		otto_up_aligned_alloc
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

/*
 * OTTO FIX (#8): bit n set = this thread holds (or is waiting for)
 * otto_mutexes[n].  Upstream's recursion check (d->active) runs only after
 * the lock is taken, so with real mutexes a thread re-entering malloc
 * (from a signal handler) deadlocked on its own lock.  The bit is set
 * before waiting so that no window is left unguarded.
 */
static _Thread_local uint32_t otto_held;

#if _MALLOC_MUTEXES > 32
#error "otto_held needs more bits"
#endif

void
otto_malloc_lock(int n)
{
	uint32_t bit = (uint32_t)1 << n;

	if (otto_held & bit)
		wrterror(NULL, "recursive call");
	otto_held |= bit;
	pthread_mutex_lock(&otto_mutexes[n]);
}

void
otto_malloc_unlock(int n)
{
	pthread_mutex_unlock(&otto_mutexes[n]);
	otto_held &= ~((uint32_t)1 << n);
}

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
	struct stat st;
	ssize_t n;
	int fd;

	if (*lenp == 0)
		return -1;
	/*
	 * OTTO FIX (#4): every program reads this at startup, so a FIFO or
	 * device here must not hang or affect them all: open without
	 * blocking and only read a regular file.
	 */
	fd = open(OTTO_MALLOC_CONF, O_RDONLY | O_CLOEXEC | O_NONBLOCK |
	    O_NOCTTY);
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return -1;
	}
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
static pthread_mutex_t otto_init_lock = PTHREAD_MUTEX_INITIALIZER;

static void
otto_atfork_prepare(void)
{
	int i;

	pthread_mutex_lock(&otto_init_lock);	/* taken before pool locks */
	for (i = 0; i < _MALLOC_MUTEXES; i++)
		_MALLOC_LOCK(i);
}

static void
otto_atfork_release(void)
{
	int i;

	for (i = _MALLOC_MUTEXES - 1; i >= 0; i--)
		_MALLOC_UNLOCK(i);
	pthread_mutex_unlock(&otto_init_lock);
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
	/* The pools are set up on first use: otto_init_pools(). */
	errno = saved_errno;
}

/*
 * Pool memory is set up on the first allocation, not when the library
 * loads, so that a program that never calls otto_* never pays for it (and
 * cannot be aborted by it, e.g. under a tight address-space limit).  It is
 * set up in multi-pool mode at once: OpenBSD switches when libpthread
 * starts its first thread, which we cannot observe.
 */
static atomic_int otto_ready;

static void
otto_init_pools(void)
{
	int saved_errno = errno;

	pthread_mutex_lock(&otto_init_lock);
	if (!atomic_load_explicit(&otto_ready, memory_order_relaxed)) {
		_malloc_init(1);
		atomic_store_explicit(&otto_ready, 1, memory_order_release);
	}
	pthread_mutex_unlock(&otto_init_lock);
	errno = saved_errno;
}

#define OTTO_READY()							\
	do {								\
		if (!atomic_load_explicit(&otto_ready,			\
		    memory_order_acquire))				\
			otto_init_pools();				\
	} while (0)

/* Allocating entry points set up the pools; freeing ones never do, so
 * that a free() before any allocation is reported as exactly that. */
void *
otto_malloc(size_t size)
{
	OTTO_READY();
	return otto_up_malloc(size);
}

void *
otto_calloc(size_t nmemb, size_t size)
{
	OTTO_READY();
	return otto_up_calloc(nmemb, size);
}

void *
otto_realloc(void *ptr, size_t size)
{
	OTTO_READY();
	return otto_up_realloc(ptr, size);
}

void
otto_free(void *ptr)
{
	otto_up_free(ptr);
}

void *
otto_malloc_conceal(size_t size)
{
	OTTO_READY();
	return otto_up_malloc_conceal(size);
}

void *
otto_calloc_conceal(size_t nmemb, size_t size)
{
	OTTO_READY();
	return otto_up_calloc_conceal(nmemb, size);
}

void
otto_freezero(void *ptr, size_t size)
{
	otto_up_freezero(ptr, size);
}

void *
otto_recallocarray(void *ptr, size_t oldnmemb, size_t nmemb, size_t size)
{
	OTTO_READY();
	return otto_up_recallocarray(ptr, oldnmemb, nmemb, size);
}

int
otto_posix_memalign(void **memptr, size_t alignment, size_t size)
{
	OTTO_READY();
	return otto_up_posix_memalign(memptr, alignment, size);
}

void *
otto_aligned_alloc(size_t alignment, size_t size)
{
	OTTO_READY();
	return otto_up_aligned_alloc(alignment, size);
}

/*
 * On unload (dlclose) and at exit: release everything the pools hold once
 * nothing is allocated any more -- region tables, cached free pages and
 * the cache arrays, chunk bookkeeping pages.  Before, every dlopen/dlclose
 * cycle leaked all of it (tens of MB with full caches).
 *
 * The pools themselves stay valid, just empty and with caching off,
 * because this also runs at exit, where other destructors or threads still
 * running may allocate afterwards.  So the pool descriptors (one mapping
 * with a guard page on each side, ~56 KB for 8 pools) are the one thing
 * kept: a thread may hold a pointer to its pool, and there is no portable
 * way to tell dlclose() from exit.  If anything is still allocated,
 * nothing is released: that memory must stay valid.
 * Called with every lock held.
 */
#define OTTO_CHUNK_PAGES	64	/* chunk_pages in alloc_chunk_info() */
#define OTTO_MAX_CI_PAGES	8192
static void *otto_ci_pages[OTTO_MAX_CI_PAGES];

static int
otto_add_page(size_t *n, void *pg)
{
	size_t i;

	for (i = 0; i < *n; i++)
		if (otto_ci_pages[i] == pg)
			return 0;
	if (*n == OTTO_MAX_CI_PAGES)
		return -1;
	otto_ci_pages[(*n)++] = pg;
	return 0;
}

static int
otto_release_all(void)
{
	struct dir_info *d;
	struct region_info *r;
	struct chunk_info *ci;
	size_t n = 0, i, k;
	u_int p, b, j;

	/* finish the frees still waiting in the delayed lists */
	for (p = 0; p < mopts.malloc_mutexes; p++) {
		d = mopts.malloc_pool[p];
		for (k = 0; k <= MALLOC_DELAYED_CHUNK_MASK; k++) {
			void *q = d->delayed_chunks[k];

			if (q == NULL)
				continue;
			d->delayed_chunks[k] = NULL;
			if ((r = find(d, q)) != NULL)
				free_bytes(d, r, q);
		}
	}
	for (p = 0; p < mopts.malloc_mutexes; p++)
		if (mopts.malloc_pool[p]->regions_free !=
		    mopts.malloc_pool[p]->regions_total)
			return 0;			/* still in use */
	for (p = 0; p < mopts.malloc_mutexes; p++) {
		d = mopts.malloc_pool[p];
		for (b = 0; b <= BUCKETS; b++)
			LIST_FOREACH(ci, &d->chunk_info_list[b], entries)
				if (otto_add_page(&n, MASK_POINTER(ci)))
					return 0;
		if (d->chunk_pages != NULL)
			for (k = 0; k < OTTO_CHUNK_PAGES; k++)
				if (otto_add_page(&n, (char *)d->chunk_pages +
				    k * MALLOC_PAGESIZE))
					return 0;
	}

	for (p = 0; p < mopts.malloc_mutexes; p++) {
		d = mopts.malloc_pool[p];
		if (d->r != NULL)
			munmap(d->r, PAGEROUND(d->regions_total *
			    sizeof(struct region_info)));
		d->r = NULL;
		d->regions_total = d->regions_free = 0;
		for (j = 0; j < MAX_SMALLCACHEABLE_SIZE; j++) {
			struct smallcache *c = &d->smallcache[j];

			for (k = 0; k < c->length; k++)
				munmap(c->pages[k], (j + 1) * MALLOC_PAGESIZE);
			c->length = 0;
		}
		for (k = 0; k < d->bigcache_size; k++)
			if (d->bigcache[k].psize != 0) {
				munmap(d->bigcache[k].page,
				    d->bigcache[k].psize << MALLOC_PAGESHIFT);
				d->bigcache[k].page = NULL;
				d->bigcache[k].psize = 0;
			}
		d->bigcache_used = 0;
		/* the cache arrays: one mapping, laid out by _malloc_init() */
		{
			size_t sz = d->bigcache_size * sizeof(struct bigcache);
			void *base = d->smallcache[0].pages;

			for (j = 0; j < MAX_SMALLCACHEABLE_SIZE; j++) {
				sz += d->smallcache[j].max * sizeof(void *);
				d->smallcache[j].max = 0;
				d->smallcache[j].pages = NULL;
			}
			if (sz > 0 && base != NULL)
				munmap(base, sz);
			d->bigcache_size = 0;
			d->bigcache = NULL;
		}
		for (b = 0; b <= BUCKETS; b++) {
			LIST_INIT(&d->chunk_info_list[b]);
			for (j = 0; j < MALLOC_CHUNK_LISTS; j++)
				LIST_INIT(&d->chunk_dir[b][j]);
		}
		d->chunk_pages = NULL;
		d->chunk_pages_used = 0;
	}
	for (i = 0; i < n; i++)
		munmap(otto_ci_pages[i], MALLOC_PAGESIZE);
	return 1;
}

__attribute__((destructor))
static void
otto_fini(void)
{
	int saved_errno = errno;

	if (!atomic_load_explicit(&otto_ready, memory_order_acquire))
		return;
	otto_atfork_prepare();			/* every lock */
	(void)otto_release_all();
	otto_atfork_release();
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

/*
 * ottomalloc test suite.
 *
 *   ./ottotest              run every test, each in a fresh process
 *   ./ottotest <name>       run one test in this process (used internally)
 *   ./ottotest -l           list the tests
 *
 * Options are read once per process, so the runner re-executes itself for
 * each test with that test's environment.  A test passes when the child ends
 * the way the table says: a clean exit, SIGABRT with a given diagnostic on
 * stderr, or SIGSEGV/SIGBUS.  Every child gets a timeout, which catches
 * deadlocks.
 */
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../ottomalloc.h"

#define TIMEOUT_SECS	60

static int failures;

#define CHECK(cond) do {						\
	if (!(cond)) {							\
		fprintf(stderr, "CHECK failed %s:%d: %s\n",		\
		    __FILE__, __LINE__, #cond);				\
		exit(1);						\
	}								\
} while (0)

static void
fill(unsigned char *p, size_t n, unsigned seed)
{
	size_t i;

	for (i = 0; i < n; i++)
		p[i] = (unsigned char)(seed + i * 31);
}

static int
check_fill(const unsigned char *p, size_t n, unsigned seed)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (p[i] != (unsigned char)(seed + i * 31))
			return 0;
	return 1;
}

/*
 * OTTO FIX (#6), found by the build matrix: with the page cache shrunk to
 * 1 or 2 slots ('<<<<<<' / '<<<<<'), unmap() indexed the big cache with an
 * uninitialised variable when freeing a 33-512 page block.  Shown reliably
 * by the -ftrivial-auto-var-init=pattern build (tests/ottotest_pattern).
 */
static void
t_bigcache_tiny(void)
{
	int i;

	for (i = 0; i < 200; i++) {
		size_t sz = (size_t)(33 + i % 400) * 4096;
		char *p = otto_malloc(sz), *q = otto_malloc(sz / 2);

		CHECK(p != NULL && q != NULL);
		memset(p, 1, sz);
		otto_free(p);
		otto_free(q);
	}
}

/*
 * The library's destructor (which releases its metadata when nothing is
 * allocated, so that dlclose() does not leak) must leave it usable: code
 * that runs later at exit -- a destructor that runs after ours, or a
 * thread still busy -- can keep allocating.
 */
static volatile int late_check_armed;

__attribute__((destructor(101)))	/* runs after default destructors */
static void
late_check(void)
{
	char *p, *q;

	if (!late_check_armed)
		return;
	p = otto_malloc(5000);
	q = otto_malloc(10);
	if (p == NULL || q == NULL)
		_exit(4);
	memset(p, 1, 5000);
	otto_free(p);
	otto_free(q);
	_exit(0);		/* the expected way out */
}

static void
t_alloc_after_destructor(void)
{
	otto_free(otto_malloc(100));	/* nothing live at exit */
	late_check_armed = 1;
	exit(3);			/* 3 if late_check never ran */
}

static volatile int busy_stop;

static void *
busy(void *arg)
{
	size_t n = (size_t)(uintptr_t)arg;

	for (;;) {
		n = (n * 1103515245 + 12345) & 0xfffff;
		otto_free(otto_malloc(n % 300000 + 1));
	}
	return NULL;
}

/* exit() while other threads are allocating must still exit cleanly. */
static void
t_exit_while_busy(void)
{
	int i, status;

	for (i = 0; i < 20; i++) {
		pid_t pid = fork();

		CHECK(pid >= 0);
		if (pid == 0) {
			pthread_t t;
			int k;

			for (k = 0; k < 8; k++)
				pthread_create(&t, NULL, busy,
				    (void *)(uintptr_t)(k + 1));
			usleep(20000);
			exit(0);
		}
		CHECK(waitpid(pid, &status, 0) == pid);
		CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	}
}

/* ---------------------------------------------------------------- basic */

static void
t_small_sizes(void)
{
	size_t sz;
	unsigned char *p;

	for (sz = 1; sz <= 4096; sz++) {
		p = otto_malloc(sz);
		CHECK(p != NULL);
		CHECK(((uintptr_t)p & 15) == 0 || sz < 16);
		fill(p, sz, (unsigned)sz);
		CHECK(check_fill(p, sz, (unsigned)sz));
		otto_free(p);
	}
}

static void
t_large_sizes(void)
{
	static const size_t sizes[] = { 4097, 8191, 8192, 65536, 100000,
	    1 << 20, (1 << 24) + 3 };
	size_t i;
	unsigned char *p;

	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		p = otto_malloc(sizes[i]);
		CHECK(p != NULL);
		fill(p, sizes[i], (unsigned)i);
		CHECK(check_fill(p, sizes[i], (unsigned)i));
		otto_free(p);
	}
}

static void
t_many_live(void)
{
	enum { N = 20000 };
	static unsigned char *v[N];
	int i;

	for (i = 0; i < N; i++) {
		size_t sz = 1 + (i * 7919) % 3000;
		v[i] = otto_malloc(sz);
		CHECK(v[i] != NULL);
		fill(v[i], sz, (unsigned)i);
	}
	for (i = 0; i < N; i++) {
		size_t sz = 1 + (i * 7919) % 3000;
		CHECK(check_fill(v[i], sz, (unsigned)i));
		otto_free(v[i]);
	}
}

static void
t_malloc0_unique(void)
{
	void *a = otto_malloc(0), *b = otto_malloc(0);

	CHECK(a != NULL && b != NULL && a != b);
	otto_free(a);
	otto_free(b);
}

static void
t_malloc0_faults(void)
{
	volatile char *p = otto_malloc(0);

	CHECK(p != NULL);
	(void)*p;			/* must fault: PROT_NONE page */
}

static void
t_malloc_huge_enomem(void)
{
	errno = 0;
	CHECK(otto_malloc(SIZE_MAX) == NULL);
	CHECK(errno == ENOMEM);
}

static void
t_free_null(void)
{
	otto_free(NULL);
	otto_free(otto_malloc(1));
	otto_free(NULL);
}

static void
t_errno_preserved(void)
{
	void *p;

	errno = 1234;
	p = otto_malloc(100);
	CHECK(p != NULL && errno == 1234);
	otto_free(p);
	CHECK(errno == 1234);
}

static void
t_calloc_zeroed(void)
{
	size_t n;
	unsigned char *p;

	for (n = 1; n < 200000; n = n * 3 + 1) {
		size_t i;

		/* dirty some memory first so reuse would show */
		p = otto_malloc(n);
		memset(p, 0xa5, n);
		otto_free(p);
		p = otto_calloc(n, 1);
		CHECK(p != NULL);
		for (i = 0; i < n; i++)
			CHECK(p[i] == 0);
		otto_free(p);
	}
}

static void
t_calloc_overflow(void)
{
	errno = 0;
	CHECK(otto_calloc(SIZE_MAX / 2, 3) == NULL);
	CHECK(errno == ENOMEM);
}

static void
t_realloc_preserves(void)
{
	static const size_t sizes[] = { 1, 15, 16, 17, 100, 2048, 2049,
	    4095, 4096, 4097, 10000, 65536, 300000, 40, 70000, 3 };
	size_t i, n = sizeof(sizes) / sizeof(sizes[0]);
	unsigned char *p = otto_malloc(sizes[0]);

	fill(p, sizes[0], 7);
	for (i = 1; i < n; i++) {
		size_t keep = sizes[i - 1] < sizes[i] ? sizes[i - 1] : sizes[i];

		p = otto_realloc(p, sizes[i]);
		CHECK(p != NULL);
		CHECK(check_fill(p, keep, 7));
		fill(p, sizes[i], 7);
	}
	otto_free(p);
}

static void
t_realloc_null(void)
{
	char *p = otto_realloc(NULL, 50);

	CHECK(p != NULL);
	memset(p, 1, 50);
	otto_free(p);
}

/*
 * Growing a large allocation in place must never clobber a mapping that
 * already sits right after it (checks the __MAP_NOREPLACE shim).
 */
static void
t_realloc_no_clobber(void)
{
	size_t pg = (size_t)sysconf(_SC_PAGESIZE);
	size_t sz = 64 * 1024, i;
	unsigned char *p = NULL, *s = MAP_FAILED;
	int try;

	/*
	 * Get a sentinel page mapped directly after a fresh 64 KiB block.
	 * Depending on how the kernel lays out mappings, either map the
	 * sentinel at the block's end, or map it first and hope the next
	 * block lands right below it.  Failed attempts stay allocated so
	 * they are not reused.
	 */
	for (try = 0; try < 256; try++) {
		unsigned char *q;

		p = otto_malloc(sz);
		CHECK(p != NULL);
		q = mmap(p + sz, pg, PROT_READ | PROT_WRITE,
		    MAP_ANON | MAP_PRIVATE, -1, 0);
		CHECK(q != MAP_FAILED);
		if (q == p + sz) {
			s = q;
			break;
		}
		munmap(q, pg);
		q = mmap(NULL, pg, PROT_READ | PROT_WRITE,
		    MAP_ANON | MAP_PRIVATE, -1, 0);
		CHECK(q != MAP_FAILED);
		p = otto_malloc(sz);
		CHECK(p != NULL);
		if (p + sz == q) {
			s = q;
			break;
		}
	}
	CHECK(s != MAP_FAILED);		/* could not set up the layout */
	fill(p, sz, 3);
	memset(s, 0xab, pg);
	p = otto_realloc(p, 16 * sz);
	CHECK(p != NULL);
	CHECK(check_fill(p, sz, 3));
	for (i = 0; i < pg; i++)
		CHECK(s[i] == 0xab);
	otto_free(p);
	munmap(s, pg);
}

/* ... but when the space after the block is free, it does grow in place. */
static void
t_realloc_grows_in_place(void)
{
	size_t sz = 64 * 1024;
	int try;

	(void)otto_malloc(1);	/* allocator metadata exists from here on */
	for (try = 0; try < 256; try++) {
		unsigned char *p, *q, *r;

		/*
		 * Kernels that place mappings top-down leave no room after a
		 * fresh block, so make some: reserve three blocks' worth,
		 * free the low two, let malloc map into that hole, then free
		 * the top block above it.
		 */
		r = mmap(NULL, 3 * sz, PROT_READ | PROT_WRITE,
		    MAP_ANON | MAP_PRIVATE, -1, 0);
		CHECK(r != MAP_FAILED);
		munmap(r, 2 * sz);
		p = otto_malloc(sz);
		CHECK(p != NULL);
		munmap(r + 2 * sz, sz);
		/* is the next 64 KiB free?  probe by mapping it, then undo */
		q = mmap(p + sz, sz, PROT_READ | PROT_WRITE,
		    MAP_ANON | MAP_PRIVATE, -1, 0);
		CHECK(q != MAP_FAILED);
		munmap(q, sz);
		if (q != p + sz)
			continue;	/* occupied; leak p and try again */
		fill(p, sz, 5);
		q = otto_realloc(p, 2 * sz);
		CHECK(q == p);
		CHECK(check_fill(q, sz, 5));
		otto_free(q);
		return;
	}
	CHECK(!"no block with free space after it");
}

static void
t_memalign(void)
{
	size_t al, sz;

	for (al = sizeof(void *); al <= (1 << 22); al <<= 1)
		for (sz = 1; sz <= (1 << 18); sz = sz * 5 + 3) {
			void *p = NULL;

			CHECK(otto_posix_memalign(&p, al, sz) == 0);
			CHECK(p != NULL && ((uintptr_t)p & (al - 1)) == 0);
			memset(p, 0x5a, sz);
			otto_free(p);
		}
}

static void
t_memalign_invalid(void)
{
	void *p = (void *)1;

	CHECK(otto_posix_memalign(&p, 3, 10) == EINVAL);
	CHECK(otto_posix_memalign(&p, sizeof(void *) / 2, 10) == EINVAL);
	CHECK(p == (void *)1);
}

/*
 * OTTO FIX (#9): C17 and C23 dropped C11's rule that the size be a multiple
 * of the alignment, and glibc never enforced it; upstream still returned
 * EINVAL, breaking callers written for those.  Any size now works; a bad
 * alignment is still EINVAL.
 */
static void
t_aligned_alloc(void)
{
	static const size_t cases[][2] = {
		{ 64, 640 }, { 64, 100 }, { 16, 17 }, { 4096, 1 },
		{ 8192, 5000 }, { 1 << 20, 3 }, { 1, 0 }, { 2, 3 },
	};
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		size_t al = cases[i][0], sz = cases[i][1];
		char *p = otto_aligned_alloc(al, sz);

		CHECK(p != NULL && ((uintptr_t)p & (al - 1)) == 0);
		CHECK(otto_malloc_usable_size(p) >= sz);
		memset(p, 0x77, sz);
		otto_free(p);
	}
	errno = 0;
	CHECK(otto_aligned_alloc(48, 96) == NULL && errno == EINVAL);
	errno = 0;
	CHECK(otto_aligned_alloc(0, 16) == NULL && errno == EINVAL);
}

/*
 * OTTO FIX (#8): calling malloc again on a thread that is already inside
 * it (here: from a signal handler) used to deadlock silently on the pool
 * mutex, because the lock is taken before upstream's recursion check.  It
 * now aborts with "recursive call".
 */
static void
reenter(int sig)
{
	(void)sig;
	otto_free(otto_malloc(100));
}

static void
t_signal_reentry(void)
{
	struct itimerval it = { { 0, 50 }, { 0, 50 } };
	int i;

	/* CPU-time timer: the runner's alarm() stays as the hang watchdog,
	 * and a thread blocked on a lock gets no further SIGPROFs */
	signal(SIGPROF, reenter);
	setitimer(ITIMER_PROF, &it, NULL);
	for (i = 0; i < 100000000; i++)
		otto_free(otto_malloc(1 + (size_t)i % 5000));
}

static void
t_recallocarray(void)
{
	unsigned char *p = otto_calloc(10, 4);
	size_t i;

	fill(p, 40, 9);
	p = otto_recallocarray(p, 10, 1000, 4);
	CHECK(p != NULL);
	CHECK(check_fill(p, 40, 9));
	for (i = 40; i < 4000; i++)
		CHECK(p[i] == 0);
	p = otto_recallocarray(p, 1000, 5, 4);
	CHECK(p != NULL && check_fill(p, 20, 9));
	otto_free(p);
	errno = 0;
	CHECK(otto_recallocarray(NULL, 0, SIZE_MAX / 2, 3) == NULL);
	CHECK(errno == ENOMEM);
}

/*
 * OTTO FIX (#1), found by fuzzing upstream rev 1.303: posix_memalign() and
 * aligned_alloc() round small requests up (1282 bytes at 4096 alignment
 * became a 4096-byte block), and recallocarray() then rejected the correct
 * old size and aborted.  The man page allows the size of any earlier
 * allocation.
 */
static void
t_recallocarray_memalign(void)
{
	static const size_t cases[][2] = {	/* alignment, size */
		{ 4096, 1282 }, { 4096, 1 }, { 2048, 600 }, { 64, 3 },
		{ 8192, 100 }, { 65536, 3000 }, { 4096, 3000 }, { 16, 2500 },
	};
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		size_t al = cases[i][0], sz = cases[i][1];
		unsigned char *p = NULL;
		size_t j;

		CHECK(otto_posix_memalign((void **)&p, al, sz) == 0);
		fill(p, sz, 4);
		p = otto_recallocarray(p, sz, sz + 5000, 1);
		CHECK(p != NULL && check_fill(p, sz, 4));
		for (j = sz; j < sz + 5000; j++)
			CHECK(p[j] == 0);
		otto_free(p);

		p = otto_aligned_alloc(al, al * ((sz + al - 1) / al));
		CHECK(p != NULL);
		p = otto_recallocarray(p, al * ((sz + al - 1) / al), 7, 1);
		CHECK(p != NULL);
		otto_free(p);
	}
}

/* OTTO FIX (#1), found by fuzzing: zero-size aligned requests too. */
static void
t_recallocarray_aligned_zero(void)
{
	void *p = otto_aligned_alloc(256, 0);

	CHECK(p != NULL);
	p = otto_recallocarray(p, 0, 10, 1);
	CHECK(p != NULL);
	otto_free(p);
}

/*
 * OTTO FIX (#5), found by fuzzing: realloc() may shrink a large block in
 * place and keep its old recorded size (so the spare pages are unmapped
 * later).  recallocarray() with the new, correct size then failed
 * upstream's "at least half the recorded size" check: 8438 -> 4097 has a
 * recorded 8438, half of which is 4219.
 */
static void
t_recallocarray_after_shrink(void)
{
	static const size_t cases[][2] = {	/* from, to */
		{ 8438, 4097 }, { 66306, 32769 }, { 149829, 74150 },
		{ 1 << 20, (1 << 19) + 1 },
	};
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		unsigned char *p = otto_malloc(cases[i][0]);

		fill(p, cases[i][0], 2);
		p = otto_realloc(p, cases[i][1]);
		CHECK(p != NULL && check_fill(p, cases[i][1], 2));
		p = otto_recallocarray(p, cases[i][1], cases[i][1] + 1, 1);
		CHECK(p != NULL && check_fill(p, cases[i][1], 2));
		CHECK(p[cases[i][1]] == 0);
		otto_free(p);
	}
}

/* With canaries, aligned chunks get the same overflow check as malloc. */
static void
t_memalign_canary_exact(void)
{
	void *p = NULL;

	CHECK(otto_posix_memalign(&p, 1024, 100) == 0);
	CHECK(otto_malloc_usable_size(p) == 100);
	otto_free(p);
}

static void
t_memalign_canary_overflow(void)
{
	char *p = NULL;

	CHECK(otto_posix_memalign((void **)&p, 1024, 100) == 0);
	p[100] = 'x';
	otto_free(p);
}

/* The misuse checks that remain: an old size larger than the block ... */
static void
t_recallocarray_oldsize_too_big(void)
{
	char *p = otto_malloc(100000);

	(void)otto_recallocarray(p, 200000, 300000, 1);
}

/* ... or far smaller than a block bigger than a page. */
static void
t_recallocarray_oldsize_too_small(void)
{
	char *p = otto_malloc(100000);

	(void)otto_recallocarray(p, 100, 300000, 1);
}

static void
t_freezero(void)
{
	char *p = otto_malloc(100), *q = otto_malloc(100000);

	memset(p, 1, 100);
	memset(q, 1, 100000);
	otto_freezero(p, 100);
	otto_freezero(q, 100000);
	otto_freezero(NULL, 10);
}

static void
t_conceal(void)
{
	unsigned char *p = otto_malloc_conceal(300), *q;
	size_t i;

	CHECK(p != NULL);
	fill(p, 300, 1);
	q = otto_calloc_conceal(100, 100);
	CHECK(q != NULL);
	for (i = 0; i < 10000; i++)
		CHECK(q[i] == 0);
	p = otto_realloc(p, 5000);
	CHECK(p != NULL && check_fill(p, 300, 1));
	otto_free(p);
	otto_free(q);
}

/* --------------------------------------------------------- usable size */

static void
t_usable_size(void)
{
	static const size_t sizes[] = { 1, 7, 16, 100, 1000, 2048, 2049,
	    4000, 4096, 5000, 100000 };
	size_t i;

	CHECK(otto_malloc_usable_size(NULL) == 0);
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		unsigned char *p = otto_malloc(sizes[i]);
		size_t u = otto_malloc_usable_size(p);

		CHECK(u >= sizes[i]);
		memset(p, 0x11, u);	/* all of it really is usable */
		otto_free(p);
	}
	{
		void *z = otto_malloc(0);
		CHECK(otto_malloc_usable_size(z) == 0);
		otto_free(z);
	}
}

/* With canaries, bytes past the request are canary, so report exactly. */
static void
t_usable_size_canaries(void)
{
	static const size_t sizes[] = { 1, 7, 16, 100, 1000, 2048, 2049,
	    4000, 4096, 5000, 100000 };
	size_t i;

	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		unsigned char *p = otto_malloc(sizes[i]);
		size_t u;

		CHECK(otto_malloc_usable_size(p) == sizes[i]);
		/*
		 * A shrinking realloc may keep the old block and its old
		 * size; what matters is that every reported byte can be
		 * written without tripping the canary check in free().
		 */
		p = otto_realloc(p, sizes[i] / 2 + 1);
		u = otto_malloc_usable_size(p);
		CHECK(u >= sizes[i] / 2 + 1 && u <= sizes[i]);
		memset(p, 0x11, u);
		otto_free(p);
	}
}

static void
t_usable_size_freed(void)
{
	char *keep = otto_malloc(64), *p = otto_malloc(64);

	otto_free(p);		/* p now waits in the delayed-free list */
	(void)otto_malloc_usable_size(p);
	otto_free(keep);
}

static void
t_usable_size_aligned(void)
{
	void *p = NULL;

	CHECK(otto_posix_memalign(&p, 8192, 3000) == 0);
	CHECK(otto_malloc_usable_size(p) >= 3000);
	memset(p, 0, otto_malloc_usable_size(p));
	otto_free(p);
}

static void
t_getsize_alias(void)
{
	void *p = otto_malloc(77);

	CHECK(otto_getsize(p) == otto_malloc_usable_size(p));
	otto_free(p);
}

static void
t_usable_size_bogus(void)
{
	char *p = otto_malloc(64);

	(void)otto_malloc_usable_size(p + 16);
}

/* ------------------------------------------------- error detection */

static void
t_double_free_F(void)
{
	void *p = otto_malloc(32);

	otto_free(p);
	otto_free(p);
}

/* Default options: caught at the latest when p leaves the delayed list. */
static void
t_double_free_default(void)
{
	enum { N = 1000 };
	static void *v[N];
	void *p;
	int i;

	for (i = 0; i < N; i++)
		v[i] = otto_malloc(32);
	p = otto_malloc(32);
	otto_free(p);
	otto_free(p);
	for (i = 0; i < N; i++)
		otto_free(v[i]);
}

/*
 * OTTO FIX (#2): a double free inside the delayed-free window is caught at
 * once with default options.  Upstream only caught it when both frees
 * happened to pick the same one of 16 slots, or later, and missed it
 * entirely if the chunk was handed out again in between.
 */
static void
t_double_free_immediate(void)
{
	int i, status;

	/* each child double-frees once and then carries on as if fine */
	for (i = 0; i < 32; i++) {
		pid_t pid = fork();

		CHECK(pid >= 0);
		if (pid == 0) {
			void *p = otto_malloc(32);

			otto_free(p);
			otto_free(p);
			_exit(0);	/* not caught */
		}
		CHECK(waitpid(pid, &status, 0) == pid);
		CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
	}
}

/* Upstream returned a freed chunk as live when the new size fit in it. */
static void
t_realloc_after_free(void)
{
	char *keep = otto_malloc(32), *p = otto_malloc(32);

	otto_free(p);
	p = otto_realloc(p, 30);
	otto_free(keep);
}

static void
t_freezero_after_free(void)
{
	char *p = otto_malloc(32);

	otto_free(p);
	otto_freezero(p, 32);
}

static void
t_recallocarray_after_free(void)
{
	char *p = otto_malloc(32);

	otto_free(p);
	(void)otto_recallocarray(p, 32, 33, 1);
}

#if defined(__linux__)
/* Is every mapping that contains [p, p+len) marked "dd" (no dump)? */
static int
not_dumped(void *p, size_t len)
{
	FILE *f = fopen("/proc/self/smaps", "r");
	char line[512];
	uintptr_t lo = 0, hi = 0, a = (uintptr_t)p;
	int in = 0, result = -1;

	CHECK(f != NULL);
	while (fgets(line, sizeof(line), f) != NULL) {
		unsigned long s, e;

		if (sscanf(line, "%lx-%lx ", &s, &e) == 2) {
			lo = s;
			hi = e;
			in = a >= lo && a < hi;
			continue;
		}
		if (in && strncmp(line, "VmFlags:", 8) == 0) {
			result = strstr(line, " dd") != NULL;
			if (!result || a + len <= hi)
				break;
			a = hi;		/* continues in the next mapping */
		}
	}
	fclose(f);
	return result == 1;
}

/*
 * OTTO FIX (#3): memory from malloc_conceal() stays out of core dumps,
 * as on OpenBSD (MAP_CONCEAL); and ordinary memory is still dumped.
 */
static void
t_conceal_nodump(void)
{
	static const size_t sizes[] = { 10, 2000, 3000, 5000, 1 << 20 };
	size_t i;

	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		char *p = otto_malloc_conceal(sizes[i]);
		char *q = otto_malloc(sizes[i]);

		CHECK(p != NULL && q != NULL);
		CHECK(not_dumped(p, sizes[i]));
		CHECK(!not_dumped(q, sizes[i]));
		p = otto_realloc(p, sizes[i] * 3);	/* still concealed */
		CHECK(not_dumped(p, sizes[i] * 3));
		otto_free(p);
		otto_free(q);
	}
}
#endif

static void
t_free_interior_chunk(void)
{
	char *p = otto_malloc(64);

	otto_free(p + 16);
}

static void
t_free_misaligned_chunk(void)
{
	char *p = otto_malloc(64);

	otto_free(p + 1);
}

static void
t_free_stack(void)
{
	char buf[64];

	otto_free(otto_malloc(1));
	otto_free(buf);
}

static void
t_free_page0(void)
{
	otto_free(otto_malloc(1));
	otto_free((void *)1);
}

static void
t_free_large_interior(void)
{
	char *p = otto_malloc(100000);

	otto_free(p + 8192);
}

static void
t_free_moved_interior(void)
{
	/* between half a page and a page: shifted towards the page end */
	char *p = otto_malloc(3000);

	otto_free(p - 16);
}

static void
t_free_libc_pointer(void)
{
	otto_free(otto_malloc(1));
	otto_free(malloc(100));
}

static void
t_free_before_init(void)
{
	char buf[16];

	otto_free(buf);
}

static void
t_overflow_canary(void)
{
	char *p = otto_malloc(20);

	p[20] = 'x';
	otto_free(p);
}

static void
t_overflow_canary_large(void)
{
	char *p = otto_malloc(5000);

	p[5000] = 'x';
	otto_free(p);
}

static void
t_freezero_short(void)
{
	char *p = otto_malloc(20);

	otto_freezero(p, 21);
}

static void
t_uaf_write(void)
{
	char *p = otto_malloc(64), *q = otto_malloc(64);

	otto_free(p);
	memset(p, 0, 64);
	otto_free(q);
}

static void
t_guard_page(void)
{
	volatile char *p = otto_malloc(65536);

	p[65535] = 1;
	p[65536] = 1;		/* must fault: guard page */
}

/* ----------------------------------------------------------- options */

static void
t_xmalloc(void)
{
	(void)otto_malloc(SIZE_MAX / 2);
}

static void
t_legacy_env_ignored(void)
{
	/* MALLOC_OPTIONS=X is set, but must not affect ottomalloc */
	CHECK(otto_malloc(SIZE_MAX / 2) == NULL);
}

/* ----------------------------------------------------------- threads */

#define NTHREADS	8

static void *
stress_thread(void *arg)
{
	enum { SLOTS = 512, ITER = 100000 };
	unsigned char *v[SLOTS] = { 0 };
	size_t sz[SLOTS] = { 0 };
	unsigned seed = (unsigned)(uintptr_t)arg * 2654435761u;
	int i;

	for (i = 0; i < ITER; i++) {
		unsigned r, s;

		seed = seed * 1103515245 + 12345;
		r = seed >> 8;
		s = r % SLOTS;
		if (v[s] != NULL) {
			if (!check_fill(v[s], sz[s], s))
				abort();
			if (r & 0x100) {
				otto_free(v[s]);
				v[s] = NULL;
				continue;
			}
		}
		sz[s] = (r & 0x7) == 0 ? (r >> 4) % 200000 : (r >> 4) % 3000;
		switch ((r >> 9) & 3) {
		case 0:
			v[s] = otto_realloc(v[s], sz[s]);
			break;
		case 1:
			otto_free(v[s]);
			v[s] = otto_calloc(1, sz[s]);
			break;
		default:
			otto_free(v[s]);
			v[s] = otto_malloc(sz[s]);
		}
		if (v[s] == NULL)
			abort();
		fill(v[s], sz[s], s);
	}
	for (i = 0; i < SLOTS; i++)
		otto_free(v[i]);
	return NULL;
}

static void
t_threads_stress(void)
{
	pthread_t t[NTHREADS];
	int i;

	for (i = 0; i < NTHREADS; i++)
		CHECK(pthread_create(&t[i], NULL, stress_thread,
		    (void *)(uintptr_t)(i + 1)) == 0);
	for (i = 0; i < NTHREADS; i++)
		pthread_join(t[i], NULL);
}

/* Memory allocated by one thread and freed by another (other pool). */
enum { XN = 4096 };
static void *xv[XN];

static void *
cross_alloc(void *arg)
{
	int i;

	(void)arg;
	for (i = 0; i < XN; i++) {
		xv[i] = otto_malloc(1 + (i * 37) % 9000);
		fill(xv[i], 1 + (i * 37) % 9000, (unsigned)i);
	}
	return NULL;
}

static void *
cross_free(void *arg)
{
	int i;

	(void)arg;
	for (i = 0; i < XN; i++) {
		if (!check_fill(xv[i], 1 + (i * 37) % 9000, (unsigned)i))
			abort();
		xv[i] = otto_realloc(xv[i], 100);
		otto_free(xv[i]);
	}
	return NULL;
}

static void
t_threads_cross_free(void)
{
	pthread_t a, b;
	int round;

	for (round = 0; round < 20; round++) {
		CHECK(pthread_create(&a, NULL, cross_alloc, NULL) == 0);
		pthread_join(a, NULL);
		CHECK(pthread_create(&b, NULL, cross_free, NULL) == 0);
		pthread_join(b, NULL);
	}
}

static volatile int stop_spinning;

static void *
spinner(void *arg)
{
	size_t n = 1;

	(void)arg;
	while (!stop_spinning) {
		n = (n * 7 + 13) % 10000;
		otto_free(otto_malloc(n + 1));
	}
	return NULL;
}

static void *
child_worker(void *arg)
{
	int j;

	(void)arg;
	for (j = 0; j < 1000; j++)
		otto_free(otto_malloc((size_t)j * 13));
	return NULL;
}

/*
 * fork() while other threads hold malloc locks must not deadlock.  The
 * child runs as many threads as there can be pools, so between them they
 * take every pool lock a spinner might have held at fork time.
 */
static void
t_fork_threads(void)
{
	enum { SPIN = 16, CHILD = 32 };
	pthread_t t[SPIN];
	int i, status;

	for (i = 0; i < SPIN; i++)
		CHECK(pthread_create(&t[i], NULL, spinner, NULL) == 0);
	for (i = 0; i < 50; i++) {
		pid_t pid = fork();

		CHECK(pid >= 0);
		if (pid == 0) {
			pthread_t c[CHILD];
			int j;

			alarm(10);
			for (j = 0; j < CHILD; j++)
				if (pthread_create(&c[j], NULL, child_worker,
				    NULL) != 0)
					_exit(3);
			for (j = 0; j < CHILD; j++)
				pthread_join(c[j], NULL);
			_exit(0);
		}
		CHECK(waitpid(pid, &status, 0) == pid);
		CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	}
	stop_spinning = 1;
	for (i = 0; i < SPIN; i++)
		pthread_join(t[i], NULL);
}

/* -------------------------------------------------------------- table */

enum expect { E_OK, E_ABORT, E_SEGV };

struct test {
	const char	*name;
	void		(*fn)(void);
	const char	*env;		/* "NAME=value" or NULL */
	enum expect	 expect;
	const char	*msg;		/* required in stderr for E_ABORT */
};

#define OPT(o)	"OTTO_MALLOC_OPTIONS=" o

static const struct test tests[] = {
	{ "small_sizes",	t_small_sizes,		NULL,	E_OK, NULL },
	{ "small_sizes_S",	t_small_sizes,		OPT("S"), E_OK, NULL },
	{ "large_sizes",	t_large_sizes,		NULL,	E_OK, NULL },
	{ "bigcache_1_slot",	t_bigcache_tiny,	OPT("<<<<<<"), E_OK, NULL },
	{ "bigcache_2_slots",	t_bigcache_tiny,	OPT("<<<<<"), E_OK, NULL },
	{ "bigcache_4_slots",	t_bigcache_tiny,	OPT("<<<<"), E_OK, NULL },
	{ "bigcache_off",	t_bigcache_tiny,	OPT("<<<<<<<"), E_OK, NULL },
	{ "large_sizes_GJ",	t_large_sizes,		OPT("GJ"), E_OK, NULL },
	{ "many_live",		t_many_live,		NULL,	E_OK, NULL },
	{ "many_live_C",	t_many_live,		OPT("C"), E_OK, NULL },
	{ "malloc0_unique",	t_malloc0_unique,	NULL,	E_OK, NULL },
	{ "malloc0_faults",	t_malloc0_faults,	NULL,	E_SEGV, NULL },
	{ "malloc_huge_enomem",	t_malloc_huge_enomem,	NULL,	E_OK, NULL },
	{ "free_null",		t_free_null,		NULL,	E_OK, NULL },
	{ "errno_preserved",	t_errno_preserved,	NULL,	E_OK, NULL },
	{ "calloc_zeroed",	t_calloc_zeroed,	NULL,	E_OK, NULL },
	{ "calloc_zeroed_J",	t_calloc_zeroed,	OPT("JJ"), E_OK, NULL },
	{ "calloc_overflow",	t_calloc_overflow,	NULL,	E_OK, NULL },
	{ "realloc_preserves",	t_realloc_preserves,	NULL,	E_OK, NULL },
	{ "realloc_preserves_C", t_realloc_preserves,	OPT("C"), E_OK, NULL },
	{ "realloc_preserves_G", t_realloc_preserves,	OPT("G"), E_OK, NULL },
	{ "realloc_preserves_R", t_realloc_preserves,	OPT("R"), E_OK, NULL },
	{ "realloc_null",	t_realloc_null,		NULL,	E_OK, NULL },
	{ "realloc_no_clobber",	t_realloc_no_clobber,	NULL,	E_OK, NULL },
	{ "realloc_in_place",	t_realloc_grows_in_place, NULL,	E_OK, NULL },
	{ "memalign",		t_memalign,		NULL,	E_OK, NULL },
	{ "memalign_invalid",	t_memalign_invalid,	NULL,	E_OK, NULL },
	{ "aligned_alloc",	t_aligned_alloc,	NULL,	E_OK, NULL },
	{ "aligned_alloc_C",	t_aligned_alloc,	OPT("C"), E_OK, NULL },
	{ "signal_reentry",	t_signal_reentry,	NULL,	E_ABORT,
	    "recursive call" },
	{ "recallocarray",	t_recallocarray,	NULL,	E_OK, NULL },
	{ "recallocarray_memalign", t_recallocarray_memalign, NULL, E_OK, NULL },
	{ "recallocarray_memalign_C", t_recallocarray_memalign, OPT("C"),
	    E_OK, NULL },
	{ "recallocarray_memalign_G", t_recallocarray_memalign, OPT("G"),
	    E_OK, NULL },
	{ "recallocarray_aligned_zero", t_recallocarray_aligned_zero, NULL,
	    E_OK, NULL },
	{ "recallocarray_aligned_zero_C", t_recallocarray_aligned_zero,
	    OPT("C"), E_OK, NULL },
	{ "recallocarray_after_shrink", t_recallocarray_after_shrink, NULL,
	    E_OK, NULL },
	{ "recallocarray_after_shrink_F", t_recallocarray_after_shrink,
	    OPT("F"), E_OK, NULL },
	{ "memalign_canary_exact", t_memalign_canary_exact, OPT("C"),
	    E_OK, NULL },
	{ "memalign_canary_overflow", t_memalign_canary_overflow, OPT("C"),
	    E_ABORT, "canary corrupted" },
	{ "recallocarray_too_big", t_recallocarray_oldsize_too_big, NULL,
	    E_ABORT, "recorded size" },
	{ "recallocarray_too_small", t_recallocarray_oldsize_too_small, NULL,
	    E_ABORT, "inconsistent" },
	{ "freezero",		t_freezero,		NULL,	E_OK, NULL },
	{ "freezero_C",		t_freezero,		OPT("C"), E_OK, NULL },
	{ "conceal",		t_conceal,		NULL,	E_OK, NULL },
	{ "usable_size",	t_usable_size,		NULL,	E_OK, NULL },
	{ "usable_size_G",	t_usable_size,		OPT("G"), E_OK, NULL },
	{ "usable_size_C",	t_usable_size_canaries,	OPT("C"), E_OK, NULL },
	{ "usable_size_aligned", t_usable_size_aligned,	NULL,	E_OK, NULL },
	{ "getsize_alias",	t_getsize_alias,	NULL,	E_OK, NULL },
	{ "usable_size_bogus",	t_usable_size_bogus,	NULL,	E_ABORT,
	    "modified chunk-pointer" },
	{ "double_free_F",	t_double_free_F,	OPT("F"), E_ABORT,
	    "double free" },
	{ "double_free_default", t_double_free_default,	NULL,	E_ABORT,
	    "double free" },
	{ "double_free_immediate", t_double_free_immediate, NULL, E_OK, NULL },
	{ "realloc_after_free",	t_realloc_after_free,	NULL,	E_ABORT,
	    "realloc of freed pointer" },
	{ "realloc_after_free_F", t_realloc_after_free,	OPT("F"), E_ABORT,
	    "realloc of freed pointer" },
	{ "freezero_after_free", t_freezero_after_free,	NULL,	E_ABORT,
	    "double free" },
	{ "recallocarray_after_free", t_recallocarray_after_free, NULL,
	    E_ABORT, "double free" },
#if defined(__linux__)
	{ "conceal_nodump",	t_conceal_nodump,	NULL,	E_OK, NULL },
#endif
	{ "free_interior_chunk", t_free_interior_chunk,	NULL,	E_ABORT,
	    "modified chunk-pointer" },
	{ "free_misaligned_chunk", t_free_misaligned_chunk, NULL, E_ABORT,
	    "modified chunk-pointer" },
	{ "free_stack",		t_free_stack,		NULL,	E_ABORT,
	    "bogus pointer" },
	{ "free_page0",		t_free_page0,		NULL,	E_ABORT,
	    "bogus pointer" },
	{ "free_large_interior", t_free_large_interior,	NULL,	E_ABORT,
	    "bogus pointer" },
	{ "free_moved_interior", t_free_moved_interior,	NULL,	E_ABORT,
	    "bogus" },
	{ "free_libc_pointer",	t_free_libc_pointer,	NULL,	E_ABORT,
	    "bogus pointer" },
	{ "free_before_init",	t_free_before_init,	NULL,	E_ABORT,
	    "called before allocation" },
	{ "alloc_after_destructor", t_alloc_after_destructor, NULL, E_OK, NULL },
	{ "exit_while_busy",	t_exit_while_busy,	NULL,	E_OK, NULL },
	{ "usable_size_freed",	t_usable_size_freed,	NULL,	E_ABORT,
	    "already freed" },
	{ "overflow_canary",	t_overflow_canary,	OPT("C"), E_ABORT,
	    "canary corrupted" },
	{ "overflow_canary_large", t_overflow_canary_large, OPT("C"), E_ABORT,
	    "canary corrupted" },
	{ "freezero_short",	t_freezero_short,	OPT("C"), E_ABORT,
	    "recorded size" },
	{ "uaf_write",		t_uaf_write,		OPT("F"), E_ABORT,
	    "write to free mem" },
	{ "guard_page",		t_guard_page,		OPT("G"), E_SEGV, NULL },
	{ "xmalloc_env",	t_xmalloc,		OPT("X"), E_ABORT,
	    "out of memory" },
	{ "legacy_env_ignored",	t_legacy_env_ignored,	"MALLOC_OPTIONS=X",
	    E_OK, NULL },
	{ "threads_stress",	t_threads_stress,	NULL,	E_OK, NULL },
	{ "threads_stress_CJG",	t_threads_stress,	OPT("CJG"), E_OK, NULL },
	{ "threads_stress_F",	t_threads_stress,	OPT("F"), E_OK, NULL },
	{ "threads_cross_free",	t_threads_cross_free,	NULL,	E_OK, NULL },
	{ "fork_threads",	t_fork_threads,		NULL,	E_OK, NULL },
};
#define NTESTS	(sizeof(tests) / sizeof(tests[0]))

/* ------------------------------------------------------------- runner */

static int
run_one(const char *self, const struct test *t)
{
	int pfd[2], status, ok;
	char out[8192];
	size_t len = 0;
	ssize_t n;
	pid_t pid;

	if (pipe(pfd) != 0)
		return 0;
	pid = fork();
	if (pid < 0)
		return 0;
	if (pid == 0) {
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[0]);
		close(pfd[1]);
		if (t->env != NULL)
			putenv((char *)t->env);
		execl(self, self, t->name, (char *)NULL);
		_exit(127);
	}
	close(pfd[1]);
	while (len < sizeof(out) - 1 &&
	    (n = read(pfd[0], out + len, sizeof(out) - 1 - len)) > 0)
		len += (size_t)n;
	out[len] = '\0';
	close(pfd[0]);
	waitpid(pid, &status, 0);

	switch (t->expect) {
	case E_OK:
		ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
		break;
	case E_ABORT:
		ok = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
		    strstr(out, t->msg) != NULL;
		break;
	default:
		ok = WIFSIGNALED(status) && (WTERMSIG(status) == SIGSEGV ||
		    WTERMSIG(status) == SIGBUS);
	}
	printf("%-24s %s\n", t->name, ok ? "ok" : "FAIL");
	if (!ok) {
		if (WIFSIGNALED(status))
			printf("    killed by signal %d\n", WTERMSIG(status));
		else
			printf("    exit status %d\n", WEXITSTATUS(status));
		if (len > 0)
			printf("    stderr: %.*s\n", (int)(len > 600 ? 600 : len),
			    out);
	}
	return ok;
}

int
main(int argc, char *argv[])
{
	size_t i;

	if (argc == 2 && strcmp(argv[1], "-l") == 0) {
		for (i = 0; i < NTESTS; i++)
			printf("%s\n", tests[i].name);
		return 0;
	}
	if (argc == 2) {
		for (i = 0; i < NTESTS; i++)
			if (strcmp(argv[1], tests[i].name) == 0) {
				/* core dumps from expected aborts are noise */
				struct rlimit rl = { 0, 0 };

				setrlimit(RLIMIT_CORE, &rl);
				alarm(TIMEOUT_SECS);
				tests[i].fn();
				return 0;
			}
		fprintf(stderr, "unknown test %s\n", argv[1]);
		return 2;
	}

	unsetenv("OTTO_MALLOC_OPTIONS");
	unsetenv("MALLOC_OPTIONS");
	for (i = 0; i < NTESTS; i++)
		if (!run_one(argv[0], &tests[i]))
			failures++;
	printf("\n%zu tests, %d failed\n", NTESTS, failures);
	return failures != 0;
}

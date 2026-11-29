/*
 * Operation-sequence fuzzer for ottomalloc.
 *
 * The input is read as a program: each step picks an operation (malloc,
 * calloc, realloc, free, posix_memalign, aligned_alloc, recallocarray,
 * freezero, the conceal variants, usable_size, rewrite, hand-off between
 * threads) and its arguments.  A shadow model remembers every live block's
 * size and fill pattern, and after each step the fuzzer checks that:
 *   - allocations succeed and are suitably aligned,
 *   - no two live blocks overlap,
 *   - contents survive realloc and are never clobbered by other operations,
 *   - calloc/recallocarray memory is zeroed,
 *   - malloc_usable_size covers the request and is really usable.
 * Any violation calls abort().  So does ottomalloc itself if it detects
 * corruption, which a correct program must never trigger.
 *
 * Builds two ways:
 *   clang -fsanitize=fuzzer,...   libFuzzer drives LLVMFuzzerTestOneInput
 *   cc (no -DOTTO_LIBFUZZER)      built-in driver, see usage()
 * Options come from OTTO_MALLOC_OPTIONS, as for any program.
 */
#include <sys/types.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../ottomalloc.h"

#define SLOTS		64
#define SHARED		16
#define MAX_SIZE	(4u << 20)

struct slot {
	unsigned char	*p;
	size_t		 size;
	unsigned char	 seed;
};

struct input {
	const uint8_t	*data;
	size_t		 len, pos;
};

static void
die(const char *what, size_t n)
{
	fprintf(stderr, "fuzz_ops: %s (%zu)\n", what, n);
	abort();
}

static unsigned
get8(struct input *in)
{
	return in->pos < in->len ? in->data[in->pos++] : 0;
}

static unsigned
get16(struct input *in)
{
	return get8(in) | get8(in) << 8;
}

static int
more(const struct input *in)
{
	return in->pos < in->len;
}

/* Sizes biased towards the interesting places: tiny, chunk and page edges. */
static size_t
getsize(struct input *in)
{
	static const size_t edges[] = { 0, 1, 15, 16, 17, 31, 32, 33, 255,
	    1023, 1024, 2047, 2048, 2049, 2050, 3000, 4095, 4096, 4097, 8191,
	    8192, 8193, 16383, 16384, 16385, 32767, 32768, 32769, 65535,
	    65536, 65537, 131072, 1 << 20, (1 << 20) + 1 };
	unsigned c = get8(in);

	switch (c & 7) {
	case 0: case 1: case 2:
		return get8(in) % 65;
	case 3: case 4:
		return get16(in) % 4097;
	case 5:
		return get16(in) * 4 + get8(in) % 16;
	case 6:
		return (get16(in) | (get8(in) << 16)) % MAX_SIZE;
	default:
		return edges[(c >> 3) % (sizeof(edges) / sizeof(edges[0]))];
	}
}

static unsigned char
pattern(unsigned char seed, size_t i)
{
	return (unsigned char)(seed ^ (i * 131) ^ (i >> 8));
}

/*
 * Every byte of the first FULL bytes is written and checked; beyond that
 * only every STRIDE-th byte, so that multi-megabyte blocks stay cheap.  The
 * set of checked offsets does not depend on the block size, which keeps
 * realloc's "prefix preserved" check exact for the checked bytes.
 */
#define FULL	8192
#define STRIDE	257

static size_t
next_checked(size_t i)
{
	if (i + 1 < FULL)
		return i + 1;
	return (i + 1 + STRIDE - 1) / STRIDE * STRIDE;
}

static void
fill(struct slot *s, unsigned char seed)
{
	size_t i;

	s->seed = seed;
	for (i = 0; i < s->size; i = next_checked(i))
		s->p[i] = pattern(seed, i);
}

static void
verify(const struct slot *s, size_t upto)
{
	size_t i;

	if (s->p == NULL)
		return;
	if (upto > s->size)
		upto = s->size;
	for (i = 0; i < upto; i = next_checked(i))
		if (s->p[i] != pattern(s->seed, i))
			die("contents changed", i);
}

/* Each thread works on its own slots, plus a shared hand-off area. */
static _Thread_local struct slot slots[SLOTS];
static struct slot shared[SHARED];
static pthread_mutex_t shared_lock = PTHREAD_MUTEX_INITIALIZER;

static void
check_new(const struct slot *s, size_t align)
{
	uintptr_t a = (uintptr_t)s->p;
	size_t i, len = s->size ? s->size : 1;

	if (s->p == NULL)
		die("allocation failed", s->size);
	if (s->size >= 16 && (a & 15) != 0)
		die("misaligned", a);
	if (align && (a & (align - 1)) != 0)
		die("misaligned for posix_memalign", align);
	if (s->size == 0)
		return;		/* malloc(0) pages are shared and PROT_NONE */
	for (i = 0; i < SLOTS; i++) {
		const struct slot *o = &slots[i];
		uintptr_t b = (uintptr_t)o->p;

		if (o == s || o->p == NULL || o->size == 0)
			continue;
		if (a < b + o->size && b < a + len)
			die("overlapping allocations", i);
	}
	/* ... and against blocks parked in the shared hand-off area */
	pthread_mutex_lock(&shared_lock);
	for (i = 0; i < SHARED; i++) {
		const struct slot *o = &shared[i];
		uintptr_t b = (uintptr_t)o->p;

		if (o->p != NULL && o->size != 0 && a < b + o->size &&
		    b < a + len)
			die("overlaps a shared block", i);
	}
	pthread_mutex_unlock(&shared_lock);
}

static void
check_zero(const struct slot *s, size_t from)
{
	size_t i;

	for (i = from; i < s->size && i < from + FULL; i++)
		if (s->p[i] != 0)
			die("not zeroed", i);
	for (; i < s->size; i += STRIDE)
		if (s->p[i] != 0)
			die("not zeroed", i);
}

static void
release(struct slot *s)
{
	verify(s, s->size);
	otto_free(s->p);
	s->p = NULL;
	s->size = 0;
}

static void
step(struct input *in)
{
	struct slot *s = &slots[get8(in) % SLOTS];
	unsigned op = get8(in) % 16, seed = get8(in);
	size_t n, m, align, old;

	verify(s, s->size);
	switch (op) {
	case 0:		/* malloc */
	case 1:
		release(s);
		s->size = getsize(in);
		s->p = otto_malloc(s->size);
		check_new(s, 0);
		fill(s, seed);
		break;
	case 2:		/* calloc */
		release(s);
		n = 1 + get8(in) % 64;
		m = getsize(in) / n;
		s->size = n * m;
		s->p = otto_calloc(n, m);
		check_new(s, 0);
		check_zero(s, 0);
		fill(s, seed);
		break;
	case 3:		/* realloc */
	case 4:
		old = s->size;
		n = getsize(in);
		s->p = otto_realloc(s->p, n);
		s->size = n;
		check_new(s, 0);
		verify(s, old);		/* prefix kept */
		fill(s, seed);
		break;
	case 5:		/* free */
		release(s);
		break;
	case 6:		/* posix_memalign */
		release(s);
		align = (size_t)1 << (3 + get8(in) % 18);
		s->size = getsize(in);
		{
			void *p = NULL;

			if (otto_posix_memalign(&p, align, s->size) != 0)
				die("posix_memalign failed", align);
			s->p = p;
		}
		check_new(s, align);
		fill(s, seed);
		break;
	case 7:		/* aligned_alloc */
		release(s);
		align = (size_t)1 << (get8(in) % 16);
		s->size = getsize(in);	/* any size: OTTO FIX (#9) */
		s->p = otto_aligned_alloc(align, s->size);
		check_new(s, align);
		fill(s, seed);
		break;
	case 8:		/* recallocarray, element size 1 */
		old = s->size;
		n = getsize(in);
		s->p = otto_recallocarray(s->p, old, n, 1);
		s->size = n;
		check_new(s, 0);
		verify(s, old);
		if (n > old)
			check_zero(s, old);
		fill(s, seed);
		break;
	case 9:		/* freezero, possibly with a shorter length */
		verify(s, s->size);
		otto_freezero(s->p, s->size ? s->size - get8(in) % (s->size +
		    1) : 0);
		s->p = NULL;
		s->size = 0;
		break;
	case 10:	/* conceal variants */
		release(s);
		s->size = getsize(in);
		if (seed & 1)
			s->p = otto_malloc_conceal(s->size);
		else {
			s->p = otto_calloc_conceal(1, s->size);
			if (s->p != NULL)
				check_zero(s, 0);
		}
		check_new(s, 0);
		fill(s, seed);
		break;
	case 11:	/* usable size: must cover the request and be writable */
		if (s->p == NULL)
			break;
		n = otto_malloc_usable_size(s->p);
		if (n < s->size)
			die("usable size too small", n);
		if (s->size > 0)
			memset(s->p + s->size, 0xee, n - s->size);
		break;
	case 12:	/* rewrite in place */
		if (s->p != NULL)
			fill(s, seed);
		break;
	case 13:	/* hand a block to the shared area (another thread's) */
	case 14:	/* take one from it */
		pthread_mutex_lock(&shared_lock);
		{
			struct slot *x = &shared[get8(in) % SHARED], t;

			verify(x, x->size);
			t = *x;
			*x = *s;
			*s = t;
		}
		pthread_mutex_unlock(&shared_lock);
		break;
	default:	/* verify everything */
		for (n = 0; n < SLOTS; n++)
			verify(&slots[n], slots[n].size);
		break;
	}
}

int	LLVMFuzzerTestOneInput(const uint8_t *, size_t);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t len)
{
	struct input in = { data, len, 0 };
	size_t i;

	while (more(&in))
		step(&in);
	for (i = 0; i < SLOTS; i++)
		release(&slots[i]);
#ifdef OTTO_LIBFUZZER
	/*
	 * libFuzzer runs inputs one at a time in one thread: empty the
	 * hand-off area too, so each input reproduces on its own.  (The
	 * built-in driver keeps it, so blocks travel between threads.)
	 */
	for (i = 0; i < SHARED; i++)
		release(&shared[i]);
#endif
	return 0;
}

#ifndef OTTO_LIBFUZZER
/* ------------------------------------------------- built-in driver */

static _Thread_local uint8_t *cur_buf;
static _Thread_local size_t cur_len;
static const char *crash_file = "fuzz-crash.bin";

/* Save the input that was running when we crashed (async-signal-safe). */
static void
on_crash(int sig)
{
	if (cur_buf != NULL) {
		int fd = open(crash_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);

		if (fd >= 0) {
			(void)!write(fd, cur_buf, cur_len);
			close(fd);
		}
	}
	signal(sig, SIG_DFL);
	raise(sig);
}

static uint64_t
xorshift(uint64_t *s)
{
	*s ^= *s << 13;
	*s ^= *s >> 7;
	*s ^= *s << 17;
	return *s;
}

struct job {
	uint64_t	seed;
	long		iters;
	time_t		until;
};

static void *
fuzz_thread(void *arg)
{
	struct job *j = arg;
	uint64_t rs = j->seed | 1;
	static const size_t maxlen = 8192;
	long it;

	cur_buf = malloc(maxlen);
	for (it = 0; j->iters < 0 || it < j->iters; it++) {
		size_t i;

		if (j->until && time(NULL) >= j->until)
			break;
		cur_len = 1 + xorshift(&rs) % maxlen;
		for (i = 0; i < cur_len; i++)
			cur_buf[i] = (uint8_t)xorshift(&rs);
		LLVMFuzzerTestOneInput(cur_buf, cur_len);
	}
	free(cur_buf);
	cur_buf = NULL;
	return NULL;
}

static void
usage(void)
{
	fprintf(stderr, "usage: fuzz_ops [-s seed] [-n inputs] [-t seconds] "
	    "[-j threads] [-o crashfile]\n"
	    "       fuzz_ops file ...       (replay inputs)\n");
	exit(2);
}

int
main(int argc, char *argv[])
{
	struct job job = { 0, -1, 0 };
	int c, threads = 1, i;
	pthread_t t[64];

	job.seed = (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 32);
	while ((c = getopt(argc, argv, "s:n:t:j:o:")) != -1) {
		switch (c) {
		case 's': job.seed = strtoull(optarg, NULL, 0); break;
		case 'n': job.iters = atol(optarg); break;
		case 't': job.until = time(NULL) + atol(optarg); break;
		case 'j': threads = atoi(optarg); break;
		case 'o': crash_file = optarg; break;
		default: usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (threads < 1 || threads > 64)
		usage();
	signal(SIGABRT, on_crash);
	signal(SIGSEGV, on_crash);
	signal(SIGBUS, on_crash);

	if (argc > 0) {			/* replay */
		for (i = 0; i < argc; i++) {
			FILE *f = fopen(argv[i], "rb");
			static uint8_t buf[1 << 20];
			size_t len;

			if (f == NULL) {
				perror(argv[i]);
				return 1;
			}
			len = fread(buf, 1, sizeof(buf), f);
			fclose(f);
			LLVMFuzzerTestOneInput(buf, len);
			printf("%s: ok\n", argv[i]);
		}
		return 0;
	}
	if (job.iters < 0 && job.until == 0)
		job.iters = 10000;
	printf("fuzz_ops: seed %#llx, %d thread(s), options \"%s\"\n",
	    (unsigned long long)job.seed, threads,
	    getenv("OTTO_MALLOC_OPTIONS") ? getenv("OTTO_MALLOC_OPTIONS") : "");
	fflush(stdout);
	{
		struct job jobs[64];

		for (i = 0; i < threads; i++) {
			jobs[i] = job;
			jobs[i].seed = job.seed + (uint64_t)i * 0x9e3779b97f4a7c15ull;
			pthread_create(&t[i], NULL, fuzz_thread, &jobs[i]);
		}
		for (i = 0; i < threads; i++)
			pthread_join(t[i], NULL);
	}
	printf("fuzz_ops: done, no failures\n");
	return 0;
}
#endif /* !OTTO_LIBFUZZER */

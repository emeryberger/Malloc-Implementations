# ottomalloc: OpenBSD malloc as a standalone library.
# Works with BSD make and GNU make 4.0 or later.
#
#   make            build libottomalloc.a and libottomalloc.so
#   make test       build and run the test suite
#   make clean
#
# malloc.c is compiled for one page size, which must equal the page size of
# the kernel it runs on (aarch64 kernels use 4K, 16K or 64K pages).  It is
# detected from the build machine; when cross-compiling, set it yourself:
#   make OTTO_PAGE_SHIFT=14        # 16 KiB pages

CC ?=		cc
CFLAGS ?=	-O2 -g
OTTO_PAGE_SHIFT != sh ./pageshift.sh
OTTO_WRONG_SHIFT != sh ./pageshift.sh wrong
# malloc.c type-puns pointers (*(uintptr_t *)&p), hence no strict aliasing.
OTTO_CFLAGS =	-std=gnu11 -fPIC -fvisibility=hidden -fno-strict-aliasing \
		-D_REENTRANT -Wall -Wno-unused-function -Wno-unused-variable \
		-Icompat
LIBS =		-lpthread

SRCS =		ottomalloc.c openbsd/malloc.c compat/thread_private.h \
		compat/tib.h compat/sys/sysctl.h ottomalloc.h

all: libottomalloc.a libottomalloc.so

ottomalloc.o: $(SRCS)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(OTTO_CFLAGS) \
	    -DOTTO_PAGE_SHIFT=$(OTTO_PAGE_SHIFT) -c ottomalloc.c -o $@

libottomalloc.a: ottomalloc.o
	rm -f $@
	ar rcs $@ ottomalloc.o

libottomalloc.so: ottomalloc.o
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -o $@ ottomalloc.o $(LIBS)

# --- tests ---------------------------------------------------------------

TEST_CONF =	tests/ottotest.conf

tests/ottomalloc_conf.o: $(SRCS)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(OTTO_CFLAGS) \
	    -DOTTO_PAGE_SHIFT=$(OTTO_PAGE_SHIFT) \
	    -DOTTO_MALLOC_CONF='"$(TEST_CONF)"' -c ottomalloc.c -o $@

tests/ottomalloc_wrongpage.o: $(SRCS)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(OTTO_CFLAGS) \
	    -DOTTO_PAGE_SHIFT=$(OTTO_WRONG_SHIFT) -c ottomalloc.c -o $@

tests/ottotest: tests/ottotest.c ottomalloc.o
	$(CC) $(CFLAGS) -Wall -o $@ tests/ottotest.c ottomalloc.o $(LIBS)

tests/opts_global: tests/opts_global.c ottomalloc.o
	$(CC) $(CFLAGS) -Wall -o $@ tests/opts_global.c ottomalloc.o $(LIBS)

tests/conf_test: tests/conf_test.c tests/ottomalloc_conf.o
	$(CC) $(CFLAGS) -Wall -DOTTO_MALLOC_CONF='"$(TEST_CONF)"' -o $@ \
	    tests/conf_test.c tests/ottomalloc_conf.o $(LIBS)

tests/pagesize_test: tests/pagesize_test.c tests/ottomalloc_wrongpage.o
	$(CC) $(CFLAGS) -Wall -o $@ tests/pagesize_test.c \
	    tests/ottomalloc_wrongpage.o $(LIBS)

# The library again, with every uninitialised local filled with a garbage
# pattern, so reads of uninitialised variables misbehave reliably.
tests/ottomalloc_pattern.o: $(SRCS)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(OTTO_CFLAGS) -ftrivial-auto-var-init=pattern \
	    -DOTTO_PAGE_SHIFT=$(OTTO_PAGE_SHIFT) -c ottomalloc.c -o $@

tests/ottotest_pattern: tests/ottotest.c tests/ottomalloc_pattern.o
	$(CC) $(CFLAGS) -Wall -o $@ tests/ottotest.c tests/ottomalloc_pattern.o \
	    $(LIBS)

tests/dlclose_test: tests/dlclose_test.c
	$(CC) $(CFLAGS) -Wall -o $@ tests/dlclose_test.c

# manual (needs root): see tests/suid.c
tests/suid: tests/suid.c ottomalloc.o
	$(CC) $(CFLAGS) -Wall -o $@ tests/suid.c ottomalloc.o $(LIBS)

TESTS =		tests/ottotest tests/ottotest_pattern tests/opts_global \
		tests/conf_test tests/pagesize_test tests/dlclose_test

test: $(TESTS) libottomalloc.so tests/fuzz_ops
	@rc=0; \
	./tests/ottotest || rc=1; \
	echo "--- again, uninitialised locals filled with a pattern"; \
	./tests/ottotest_pattern | grep -v ' ok$$' || true; \
	./tests/ottotest_pattern >/dev/null || rc=1; \
	./tests/opts_global || rc=1; \
	./tests/conf_test || rc=1; \
	sh tests/check_pagesize.sh tests/pagesize_test || rc=1; \
	sh tests/check_exports.sh libottomalloc.so || rc=1; \
	./tests/dlclose_test || rc=1; \
	sh tests/replay.sh tests/fuzz_ops || rc=1; \
	exit $$rc

# --- fuzzing -------------------------------------------------------------
#
#   make fuzz                 built-in random driver under ASan+UBSan,
#                             FUZZ_SECS seconds per option set
#   make fuzz-libfuzzer CC=clang      coverage-guided, needs libFuzzer
#
# A failing input is saved as tests/fuzz-crash-<options>.bin; replay it
# with: OTTO_MALLOC_OPTIONS=<options> ./tests/fuzz_ops <file>

SAN =		-fsanitize=address,undefined -fno-sanitize-recover=all \
		-fno-omit-frame-pointer
FUZZ_SECS =	30
FUZZ_OPTS =	none C F G J JJ S R U CFGJ "<<<<<<" ">>>>" "++++" "--"

tests/ottomalloc_san.o: $(SRCS)
	$(CC) -O1 -g $(SAN) $(CPPFLAGS) $(OTTO_CFLAGS) \
	    -DOTTO_PAGE_SHIFT=$(OTTO_PAGE_SHIFT) -c ottomalloc.c -o $@

tests/fuzz_ops: tests/fuzz_ops.c tests/ottomalloc_san.o
	$(CC) -O1 -g $(SAN) -Wall -o $@ tests/fuzz_ops.c \
	    tests/ottomalloc_san.o $(LIBS)

fuzz: tests/fuzz_ops
	@rc=0; for o in $(FUZZ_OPTS); do \
	    [ "$$o" = none ] && v= || v=$$o; \
	    for j in 1 4; do \
	        OTTO_MALLOC_OPTIONS="$$v" ./tests/fuzz_ops -j $$j \
	            -t $(FUZZ_SECS) -o "tests/fuzz-crash-$$o-j$$j.bin" \
	            || { echo "FAILED: options '$$v', $$j thread(s)"; rc=1; }; \
	    done; \
	done; exit $$rc

# Data races: the threaded fuzz driver under ThreadSanitizer (clang or gcc);
# TSan exits non-zero on any report.
tests/fuzz_ops_tsan: tests/fuzz_ops.c $(SRCS)
	$(CC) -O1 -g -fsanitize=thread $(CPPFLAGS) $(OTTO_CFLAGS) \
	    -DOTTO_PAGE_SHIFT=$(OTTO_PAGE_SHIFT) -o $@ tests/fuzz_ops.c \
	    ottomalloc.c $(LIBS)

tsan: tests/fuzz_ops_tsan
	./tests/fuzz_ops_tsan -j 4 -t $(FUZZ_SECS)

tests/fuzz_ops_libfuzzer: tests/fuzz_ops.c $(SRCS)
	$(CC) -O1 -g -fsanitize=fuzzer,address,undefined $(CPPFLAGS) \
	    $(OTTO_CFLAGS) -DOTTO_PAGE_SHIFT=$(OTTO_PAGE_SHIFT) \
	    -DOTTO_LIBFUZZER -o $@ tests/fuzz_ops.c ottomalloc.c $(LIBS)

fuzz-libfuzzer: tests/fuzz_ops_libfuzzer
	mkdir -p tests/corpus
	./tests/fuzz_ops_libfuzzer -max_total_time=$(FUZZ_SECS) tests/corpus

clean:
	rm -f ottomalloc.o libottomalloc.a libottomalloc.so \
	    tests/ottomalloc_conf.o tests/ottomalloc_wrongpage.o \
	    tests/ottomalloc_san.o tests/ottomalloc_pattern.o tests/fuzz_ops tests/fuzz_ops_libfuzzer tests/fuzz_ops_tsan \
	    $(TESTS) tests/suid $(TEST_CONF)

.PHONY: all test clean fuzz fuzz-libfuzzer tsan

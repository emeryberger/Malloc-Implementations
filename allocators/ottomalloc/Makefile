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

# manual (needs root): see tests/suid.c
tests/suid: tests/suid.c ottomalloc.o
	$(CC) $(CFLAGS) -Wall -o $@ tests/suid.c ottomalloc.o $(LIBS)

TESTS =		tests/ottotest tests/opts_global tests/conf_test \
		tests/pagesize_test

test: $(TESTS) libottomalloc.so
	@rc=0; \
	./tests/ottotest || rc=1; \
	./tests/opts_global || rc=1; \
	./tests/conf_test || rc=1; \
	sh tests/check_pagesize.sh tests/pagesize_test || rc=1; \
	sh tests/check_exports.sh libottomalloc.so || rc=1; \
	exit $$rc

clean:
	rm -f ottomalloc.o libottomalloc.a libottomalloc.so \
	    tests/ottomalloc_conf.o tests/ottomalloc_wrongpage.o \
	    $(TESTS) tests/suid $(TEST_CONF)

.PHONY: all test clean

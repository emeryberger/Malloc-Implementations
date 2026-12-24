WARNINGS = -Wextra -Wall -Wwrite-strings -Wstrict-prototypes \
           -Wmissing-prototypes -Wno-long-long -Wstrict-aliasing=2

# To build libtlsf, which replaces the system allocator, use ../CMakeLists.txt.

CFLAGS+= -g -O2 -fPIC # $(WARNINGS)
CFLAGS+= -DTLSF_USE_LOCKS=1
CFLAGS+= -DUSE_MMAP=1
# CFLAGS+= -DUSE_SBRK=1

# CFLAGS+=-ftest-coverage -fprofile-arcs
CC=gcc

all: tlsf.o

tlsf.o: tlsf.h tlsf.c Makefile

clean:
	$(RM) -rf *.o *~ *.c.gcov *.gcda *.gcno

indent:
	indent -kr -l120 -br -ce -npsl -nut -i4 *.[hc]


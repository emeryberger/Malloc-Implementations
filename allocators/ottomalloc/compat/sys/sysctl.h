/*
 * Stand-in for <sys/sysctl.h>.  malloc.c uses sysctl(2) for exactly one
 * thing: reading the system-wide options from vm.malloc_conf.  Other systems
 * have no such sysctl (and glibc no longer ships this header), so ottomalloc
 * reads the first line of a file instead; see otto_read_conf() in
 * ottomalloc.c.  This header shadows the system one on purpose.
 */
#ifndef OTTO_SYS_SYSCTL_H
#define OTTO_SYS_SYSCTL_H

#include <stddef.h>

#define CTL_VM			2
#define VM_MALLOC_CONF		12

int	otto_read_conf(char *, size_t *);

#define sysctl(mib, n, old, oldlenp, new, newlen)			\
	((void)(mib), (void)(n), (void)(new), (void)(newlen),		\
	    otto_read_conf((old), (oldlenp)))

#endif /* OTTO_SYS_SYSCTL_H */

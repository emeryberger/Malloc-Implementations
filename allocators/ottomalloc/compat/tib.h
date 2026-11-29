/*
 * Stand-in for OpenBSD's <tib.h> (thread information block).  malloc.c only
 * reads TIB_GET()->tib_tid, to spread threads over its pools.  Any small
 * per-thread number does that job, so ottomalloc hands out sequential ids
 * from a thread-local variable instead of asking the kernel.
 */
#ifndef OTTO_TIB_H
#define OTTO_TIB_H

struct otto_tib {
	unsigned int	tib_tid;
};

struct otto_tib	*otto_tib_get(void);

#define TIB_GET()	otto_tib_get()

#endif /* OTTO_TIB_H */

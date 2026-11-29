/*
 * Linked against a copy of the library built for the wrong page size; see
 * check_pagesize.sh.  Getting as far as main() is already a failure.
 */
#include <stdio.h>

#include "../ottomalloc.h"

int
main(void)
{
	char *p;

	p = otto_malloc(100);
	otto_free(p);
	printf("library started despite the wrong page size\n");
	return 0;
}

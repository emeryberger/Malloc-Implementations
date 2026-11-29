/*
 * Manual test: OTTO_MALLOC_OPTIONS must be ignored in set-user-ID programs.
 * Needs root, so "make test" doesn't run it:
 *
 *   make tests/suid
 *   sudo chown root tests/suid && sudo chmod 4755 tests/suid
 *   OTTO_MALLOC_OPTIONS=X ./tests/suid        # as a normal user
 *
 * With 'X' honoured, the failed allocation below would abort with
 * "out of memory"; ignored, it returns NULL and this prints "ok".
 */
#include <stdint.h>
#include <stdio.h>

#include "../ottomalloc.h"

int
main(void)
{
	if (otto_malloc(SIZE_MAX / 2) == NULL) {
		printf("suid ok: OTTO_MALLOC_OPTIONS was ignored\n");
		return 0;
	}
	printf("suid FAIL: allocation unexpectedly succeeded\n");
	return 1;
}

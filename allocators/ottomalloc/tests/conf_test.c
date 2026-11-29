/*
 * The system-wide options file (/etc/ottomalloc.conf in a normal build).
 * This test links against a copy of the library built with
 * -DOTTO_MALLOC_CONF=\"<path>\" and writes that file itself.  Options are
 * read when the library loads, so each case runs in a freshly exec'd
 * process.
 */
#include <sys/resource.h>
#include <sys/wait.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../ottomalloc.h"

#ifndef OTTO_MALLOC_CONF
#error "build with -DOTTO_MALLOC_CONF=\"path\""
#endif

static int failures;
static const char *self;

/* Write conf (NULL: no file), then see whether 'X' took effect. */
static void
check(const char *name, const char *conf, int expect_abort)
{
	int status, aborted;
	pid_t pid;

	unlink(OTTO_MALLOC_CONF);
	if (conf != NULL) {
		FILE *f = fopen(OTTO_MALLOC_CONF, "w");

		if (f == NULL) {
			perror(OTTO_MALLOC_CONF);
			failures++;
			return;
		}
		fputs(conf, f);
		fclose(f);
	}
	pid = fork();
	if (pid == 0) {
		execl(self, self, "child", (char *)NULL);
		_exit(127);
	}
	waitpid(pid, &status, 0);
	aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
	if (aborted == expect_abort && (aborted || (WIFEXITED(status) &&
	    WEXITSTATUS(status) == 0)))
		printf("%-24s ok\n", name);
	else {
		printf("%-24s FAIL\n", name);
		failures++;
	}
}

int
main(int argc, char *argv[])
{
	struct rlimit rl = { 0, 0 };

	if (argc == 2 && strcmp(argv[1], "child") == 0) {
		setrlimit(RLIMIT_CORE, &rl);
		(void)otto_malloc(SIZE_MAX / 2);
		return 0;		/* returned NULL: no 'X' */
	}
	self = argv[0];
	unsetenv("OTTO_MALLOC_OPTIONS");
	check("conf_missing", NULL, 0);
	check("conf_x", "X\n", 1);
	check("conf_x_no_newline", "X", 1);
	check("conf_only_first_line", "J\nX\n", 0);
	/* longer than the internal buffer: truncated, never overflowed */
	check("conf_long_line", "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX"
	    "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX\n", 1);
	check("conf_empty", "", 0);
	unlink(OTTO_MALLOC_CONF);
	return failures != 0;
}

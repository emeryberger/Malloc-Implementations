# ottomalloc tests

Run everything with `make test` from `allocators/ottomalloc`.

| Program | What it covers |
|---------|----------------|
| `ottotest.c` | The main suite: the whole `otto_*` API, error detection (double free, bad pointers, canaries, use after free, guard pages), option handling, threads, and `fork()`. The runner re-executes itself for each test, because options are read once per process. Every test lists the outcome it expects: a clean exit, `SIGABRT` with a given message, or `SIGSEGV`. `./tests/ottotest -l` lists the tests, and `./tests/ottotest <name>` runs one of them. |
| `opts_global.c` | A program that defines `otto_malloc_options` gets those options. |
| `conf_test.c` | The system-wide options file. It links a copy of the library built to read `tests/ottotest.conf` instead of `/etc/ottomalloc.conf`. |
| `check_pagesize.sh`, `pagesize_test.c` | A build for the wrong page size refuses to start and says why. |
| `check_exports.sh` | The shared library exports `otto_*` and nothing else. It uses `nm -D`, so it works on ELF systems (Linux, the BSDs) but not macOS. |
| `suid.c` | Manual, because it needs root. `OTTO_MALLOC_OPTIONS` is ignored in set-user-ID programs. Instructions are in the file. |

Some checks were confirmed to have teeth by mutation testing: the matching test fails when the corresponding protection is deliberately broken. That was done for in-place realloc clobbering, missing locks, missing fork handlers, usable size with canaries, the option variable name, and the freed-pointer check in `usable_size`.

The 2010-based tests (`poc*.c`, `guard.c`, `nullpage.c`, `stress.c`) are in git under the tag `ottomalloc-2010-fixed`.

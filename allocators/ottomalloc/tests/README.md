# ottomalloc tests

These are small C programs that link directly against `ottomalloc_linux.o` and call the `otto_*` API.

Build one:

```sh
cc -O1 <test>.c ../ottomalloc_linux.o -o <test> -lpthread
```

| Test | How to run | Result on the patched build |
|------|------------|-----------------------------|
| `poc.c` | `./poc usable0` | `usable_size(malloc(0))` is 0 (the original returned about 2^64) |
|  | `./poc nullpool` | returns 0 (the original segfaulted) |
| `poc2.c` | `./poc2 dfree` | `double free` reported, then abort (the original handed the same pointer to two live allocations) |
|  | `MALLOC_OPTIONS=J ./poc2 junkoverflow` | `modified chunk-pointer`, and the neighbouring chunk is left intact |
| `poc3.c` | `MALLOC_OPTIONS=a ./poc3 2>&1 \| od -c` (build with `-O0`) | clean message with no stack bytes (it overrides `readlink` to fail, to imitate FreeBSD without /proc) |
| `nullpage.c` | `MALLOC_OPTIONS=a ./nullpage free 1` (also `realloc 1`, `usable 1`) | `bogus pointer` |
| `guard.c` | `MALLOC_OPTIONS=G ./guard` | `guard ok` |
| `suid.c` | `chmod 4755` it as root, then run as an unprivileged user with `MALLOC_OPTIONS=a` | aborts on the double free, which shows the environment is ignored |
| `stress.c` | `MALLOC_OPTIONS=<opt> ./stress` | `ok`, using 4 threads, random malloc/calloc/realloc/free with content checks, and 20 forks |

Option sets used for the regression run: (none), J, Z, G, F, S, R, `>>`, `<<<<<<<`, H, P, p, GJ.

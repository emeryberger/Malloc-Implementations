# ottomalloc: project context

## What this is
- This is the current OpenBSD `malloc.c` (rev 1.303, fetched from the openbsd/src GitHub mirror on 2026-11-28), built as a library that exports only `otto_*` functions (see `ottomalloc.h`). It never replaces the system `malloc`.
- `openbsd/malloc.c` is **byte-for-byte upstream. Never edit it.** All porting is done in `ottomalloc.c`, which includes system headers, sets up shims and `#define` renames (`malloc` becomes `otto_malloc`, and so on), then `#include`s `openbsd/malloc.c`, then adds the glue. `compat/` shadows OpenBSD-only headers (`thread_private.h`, `tib.h`, `sys/sysctl.h`).
- To update upstream, replace `openbsd/malloc.c` and run `make test`.
- The fork (github.com/dumas777/Malloc-Implementations-OpenBSD-) contains only this allocator. The 2010 port with 13 security fixes is tagged `ottomalloc-2010-fixed`, and `SECURITY_REVIEW.md` describes it.

## Requirements (from the owner)
- Must build and work on **x86_64 and aarch64**. Other OpenBSD architectures are a stretch goal. FreeBSD 15.1 amd64 is the main target, and Linux (glibc 2.36 or later) must keep working. Cygwin is nice to have. Native Windows is out of scope.
- Use **test-driven development**: write or extend tests in `tests/` first, see them fail, then implement. Check new tests by mutation (break the code on purpose and confirm the test fails).
- Every detected error aborts (upstream behaviour). The 2010 non-fatal `a` option is intentionally gone.

## Design decisions
- Page size: malloc.c's compile-time page size must **equal** the kernel's, because it finds a chunk's page by masking the pointer. The Makefile detects it (`pageshift.sh`), cross builds pass `OTTO_PAGE_SHIFT`, and `otto_init()` aborts with a clear message on a mismatch. The valid range is 12 to 16, because chunk sizes are stored in a u_short.
- Locks are an array of 32 `pthread_mutex_t`. That is safe because pthread allocating through the system malloc never re-enters this library. `pthread_atfork` takes all the locks in order; malloc.c never holds two pool locks at once.
- The constructor `otto_init()` calls `_malloc_init(1)`, so the library is always in multi-pool mode. The thread id is a sequential `_Thread_local` counter.
- `__MAP_NOREPLACE` is `MAP_EXCL` on FreeBSD. On Linux it is `MAP_FIXED_NOREPLACE`, and `MAP_FIXED` is enabled only after a probe shows the kernel refuses to replace a mapping (older kernels ignore the flag). Elsewhere `MAP_FIXED` is 0, which turns the call into a hint.
- `MAP_CONCEAL` must be **non-zero**, because malloc.c recognises the conceal pool by `mmap_flag != 0`. It is `MAP_NOCORE` on FreeBSD and `MAP_NONBLOCK` on Linux (a no-op flag there, so conceal pages still appear in core dumps on Linux).
- Options come from `/etc/ottomalloc.conf` (first line) instead of `sysctl vm.malloc_conf`, from `OTTO_MALLOC_OPTIONS` (getenv is wrapped, and the variable is ignored when issetugid), and from `otto_malloc_options`.
- `MALLOC_STATS` is off (`MALLOC_SMALL`), because it needs OpenBSD's `RBT_*`, `utrace` and `ktrace`.
- `otto_malloc_usable_size` is not in upstream. It validates the pointer the way `free` does, also rejects pointers still in the delayed-free list, and returns the requested size when canaries (`C`) are on.

## Open items
- Not yet run on FreeBSD, on aarch64, or on 16K/64K-page kernels. There is no cross toolchain or qemu-user on the LMDE VM.
- `tests/suid.c` is manual and needs root.

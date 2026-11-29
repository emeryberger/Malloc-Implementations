# ottomalloc: project context

## What this is
- This is the current OpenBSD `malloc.c` (rev 1.303, fetched from the openbsd/src GitHub mirror on 2026-11-28), built as a library that exports only `otto_*` functions (see `ottomalloc.h`). It never replaces the system `malloc`.
- `openbsd/malloc.c` is upstream rev 1.303 **plus ottomalloc's fixes**, each marked `OTTO FIX (#n)`. The owner wants upstream bugs fixed here.
  - The pristine import is the git commit "Import OpenBSD malloc.c rev 1.303, unmodified".
  - `openbsd/patches/ottomalloc-fixes.patch` holds all the malloc.c fixes as one patch against it. Regenerate the patch after every malloc.c change, and check that applying it to the pristine file reproduces the source.
- Porting code stays out of malloc.c. `ottomalloc.c` includes system headers, sets up shims and `#define` renames (`malloc` becomes `otto_malloc`, and so on), then `#include`s `openbsd/malloc.c`, then adds the glue. `compat/` shadows OpenBSD-only headers (`thread_private.h`, `tib.h`, `sys/sysctl.h`).
- To update upstream: take the new malloc.c, apply the patch (drop any fixes upstream has adopted), then run `make test`.
- The fork (github.com/dumas777/Malloc-Implementations-OpenBSD-) contains only this allocator. The 2010 port with 13 security fixes is tagged `ottomalloc-2010-fixed`; `SECURITY_REVIEW-2010.md` describes it.

## Requirements (from the owner)
- Must build and work on **x86_64 and aarch64**. Other OpenBSD architectures are a stretch goal. FreeBSD 15.1 amd64 is the main target, and Linux (glibc 2.36 or later) must keep working. Cygwin is nice to have. Native Windows is out of scope.
- The code must stay portable. Any architecture-specific optimisation must also be done for aarch64.
- Use **test-driven development**: write or extend tests in `tests/` first, see them fail, then implement. Check new tests by mutation (break the code on purpose and confirm the test fails).
- Fix upstream bugs in this repo, marked `OTTO FIX (#n)`, each with a test.
- Every detected error aborts (upstream behaviour). The 2010 non-fatal `a` option is intentionally gone.

## Design decisions
- **Page size.** malloc.c's compile-time page size must **equal** the kernel's, because it finds a chunk's page by masking the pointer. The Makefile detects it (`pageshift.sh`), cross builds pass `OTTO_PAGE_SHIFT`, and `otto_init()` aborts with a clear message on a mismatch. The valid range is 12 to 16, because chunk sizes are stored in a u_short.
- **Locks.** An array of 32 `pthread_mutex_t`. That is safe because pthread allocating through the system malloc never re-enters this library. A `_Thread_local` bitmask of held locks turns same-thread re-entry (for example from a signal handler) into a "recursive call" abort instead of a deadlock (#8). `pthread_atfork` takes all the locks in order; malloc.c never holds two pool locks at once.
- **Initialisation.** The constructor `otto_init()` only checks the page size, probes `MAP_FIXED_NOREPLACE` and registers the fork handlers. The pools are set up lazily: upstream's entry points are renamed `otto_up_*`, and the exported `otto_*` wrappers call `otto_init_pools()` (`_malloc_init(1)` under `otto_init_lock`, so the library is always in multi-pool mode) on the first allocating call. `otto_free`/`otto_freezero` never initialise. The thread id is a sequential `_Thread_local` counter.
- **Unload/exit.** The destructor `otto_fini()` takes every lock, flushes the delayed-free lists, and, only if nothing is allocated, releases the region tables, caches (turning caching off), cache arrays and chunk_info pages. The pools stay valid. The pool-descriptor mapping is deliberately kept (about 56 KB per dlopen cycle), because at exit a running thread may still hold a pointer to it. Don't put PROT_NONE guard pages in the library's static data: LeakSanitizer and conservative GCs scan it.
- **`__MAP_NOREPLACE`.** It is `MAP_EXCL` on FreeBSD. On Linux it is `MAP_FIXED_NOREPLACE`, and `MAP_FIXED` is enabled only after a probe shows the kernel refuses to replace a mapping. Elsewhere `MAP_FIXED` is 0, which turns the call into a hint.
- **`MAP_CONCEAL`.** It must be **non-zero**, because malloc.c recognises the conceal pool by `mmap_flag != 0`.
  - FreeBSD: `MAP_NOCORE`.
  - Linux: a private bit that the `otto_mmap()` wrapper strips and turns into `madvise(MADV_DONTDUMP)` (#3).
  - macOS: only a hint.
- **Options.**
  - Sources, in order: the first line of `/etc/ottomalloc.conf` (instead of `sysctl vm.malloc_conf`); `OTTO_MALLOC_OPTIONS`, through a wrapped getenv, ignored when issetugid; then `otto_malloc_options`.
  - The config file is read only if it is a regular file, and it is opened non-blocking (#4).
- **No `MALLOC_STATS`** (`MALLOC_SMALL`): it needs OpenBSD's `RBT_*`, `utrace` and `ktrace`.
- **`otto_malloc_usable_size`** is not in upstream. It validates the pointer the way `free` does, also rejects pointers still in the delayed-free list, and returns the requested size when canaries (`C`) are on.
- **`aligned_alloc`** follows C17/C23 and accepts any size (#9).

## Testing
- `make test` runs:
  - the unit suite twice (the second build uses `-ftrivial-auto-var-init=pattern`);
  - the config, page-size and export checks;
  - replays of `tests/regressions/*.bin`.
- `make fuzz CC=clang` runs the op-sequence fuzzer (`tests/fuzz_ops.c`) under ASan+UBSan for every option set.
- `make fuzz-libfuzzer CC=clang` runs the coverage-guided version.
- `make tsan CC=clang` runs the threaded driver under ThreadSanitizer.
- An input that ever found a bug goes into `tests/regressions/`, named `<what>-<options>-j<threads>.bin`.
- Security findings and their status are in `SECURITY_REVIEW.md`.

## Open items
- Not yet run on FreeBSD, on aarch64, or on 16K/64K-page kernels. clang and llvm are installed on the LMDE VM; it has no aarch64 cross toolchain or qemu-user.
- `tests/suid.c` is manual and needs root.
- Each dlopen/dlclose cycle still leaks the pool descriptors (about 56 KB, 2–3 mappings); see Unload/exit above.

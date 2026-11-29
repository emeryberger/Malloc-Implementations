# ottomalloc security review

**Scope:** the current port. That is OpenBSD `lib/libc/stdlib/malloc.c` rev 1.303 (`openbsd/malloc.c`) plus everything ottomalloc adds: `ottomalloc.c`, `compat/`, the build and the API in `ottomalloc.h`.
**Date:** 2026-11-28
**Tested on:** Linux x86_64 (glibc 2.41, gcc 14, clang 19). FreeBSD and aarch64 have been reviewed for portability but not run.
**Earlier review:** the 2010-based port is covered in `SECURITY_REVIEW-2010.md`.

## Method

| What | How |
|------|-----|
| Unit tests | `tests/ottotest.c`, 80 tests, each in a fresh process with its own options. `make test` runs them twice, the second time with every uninitialised local filled with a garbage pattern (`-ftrivial-auto-var-init=pattern`). Every fix below was written test-first: the test failed before the fix and passes after it. |
| Mutation checks | Protections were broken on purpose to confirm the tests catch it: locks, fork handlers, in-place realloc clobbering, canary-aware usable size, the option variable name, delayed-free checks. Five planted allocator bugs were used to check the fuzzer. |
| Fuzzing | `tests/fuzz_ops.c` reads its input as a sequence of allocator operations and checks every result against a shadow model: contents, alignment, overlap, zeroing, usable size. It runs under ASan+UBSan with a built-in random driver (1 and 4 threads, cross-thread hand-off) and with coverage-guided libFuzzer, across option sets. Inputs that found bugs are replayed by `make test` (`tests/regressions/`). |
| Build matrix | gcc and clang at -O0, -O2, -O3 and -Os, plus LTO, all passing `make test`. The unit suite also ran under ASan+UBSan and TSan, and the threaded fuzzer under TSan (`make tsan`). Strict warnings, and `clang --analyze`. |
| Integration | Shared and static linking, a dlopen/dlclose leak budget (`tests/dlclose_test.c`), allocation from destructors after the library's own and exit while threads allocate, LD_PRELOAD of the `.so`, dlopen/dlclose then fork, C++ global `new`/`delete`, 48 threads plus 6000 short-lived ones (10.8M ops), fork, vfork and posix_spawn storms, signals, `ulimit -v` exhaustion, huge and overflowing sizes, RSS and mapping-count leak checks, and option handling. |
| Manual review | The glue code in full. In upstream: the code each fix touches, the size and overflow arithmetic, option parsing and pool limits. |

## Findings

"Upstream" means the bug is in OpenBSD's code. "Port" means it is in what ottomalloc adds. Every fix is marked `OTTO FIX (#n)` in the source, and the upstream ones are in `openbsd/patches/ottomalloc-fixes.patch`.

| # | Where | Severity | Problem | Found by | Status |
|---|-------|----------|---------|----------|--------|
| 1 | upstream | Low | `posix_memalign`/`aligned_alloc` record a size rounded up for alignment, so `recallocarray` rejects the correct old size and aborts. With canaries on, aligned chunks also had no overflow canary. | fuzzing | Fixed |
| 2 | upstream | **Medium** | With default options a double free inside the delayed-free window is caught only 1 time in 16. If the chunk is handed out again in between, it is never caught, and two callers end up owning the same memory. `realloc` of a just-freed chunk can hand it back as live. | 2010 review, then a test | Fixed |
| 3 | port | Low | On Linux, `malloc_conceal` memory appeared in core dumps; OpenBSD's `MAP_CONCEAL` keeps it out. | review | Fixed (`MADV_DONTDUMP`) |
| 4 | port | Low | A FIFO or device at `/etc/ottomalloc.conf` would hang every program that uses the library at startup. Only root can create it. | review | Fixed |
| 5 | upstream | Low | After `realloc` shrinks a large block in place, which keeps the old recorded size, `recallocarray` rejects the new, correct size and aborts. | fuzzing | Fixed |
| 6 | upstream | **Medium** | `unmap()`: with the big page cache shrunk below 4 slots (options `<<<<<` and `<<<<<<`), the slot index is used uninitialised. Freeing a block of 33 to 512 pages then reads and writes `bigcache[]` out of bounds. | gcc warning, then pattern-init build | Fixed |
| 7 | upstream | Info | An `mprotect` failure message printed the wrong pointer, which could be unset. | gcc warning | Fixed |
| 8 | port | Low | Re-entering malloc on the same thread (from a signal handler) deadlocked silently, because the lock is taken before upstream's recursion check. It now aborts with "recursive call". | integration test | Fixed |
| 9 | upstream | Low (compat) | `aligned_alloc` refused sizes that are not a multiple of the alignment. That is C11; C17 and C23 and glibc accept any size. | integration test | Fixed |
| 10 | upstream | Info | `findpool()` reads the caller's pool's `func` field after dropping that pool's lock: a data race. Only the function name in error messages is affected. | TSan on the threaded fuzzer | Fixed |

### Severity notes
- **#2** is a classic exploitation primitive. A double free that goes unnoticed lets two parts of a program share one chunk. Upstream accepted the gap by default and left the full check to the `F` option. The fix is the same 16-pointer comparison `F` already does, without `F`'s more expensive junk validation.
- **#6** corrupts allocator metadata, but only when a program runs with a shrunken cache. The environment variable is ignored in setuid programs, and `/etc/ottomalloc.conf` is root's, so an attacker would need to control a normal program's environment.
- **#1, #5 and #9** are false aborts (denial of service), not memory corruption. Since every error is fatal, a false abort is still a crash.

## Residual risks and limitations

- **Not run on FreeBSD or aarch64.** The code has no architecture-specific paths besides page size, which is detected at build time and checked at startup. The FreeBSD paths (`MAP_EXCL`, `MAP_NOCORE`, `issetugid`, `getprogname`) are reviewed but untested.
- **The setuid path is untested:** it needs root (`tests/suid.c`).
- **A double free after the chunk was handed out again is undetectable by design.** The second free looks like the new owner's legitimate free. `F` and `C` narrow other windows.
- **dlopen/dlclose (mitigated):** each load/unload cycle leaked all allocator memory, about 57 mappings and 17 MB with full caches. The library now sets up its pools on first use. On unload and at exit, if nothing is allocated, it releases the region tables, cached pages, cache arrays and chunk bookkeeping. It deliberately keeps the pool descriptors: one mapping with guard pages, about 56 KB for 8 pools. At exit a still-running thread may hold a pointer to its pool, and there is no portable way to tell dlclose() from exit. If anything is still allocated at unload, nothing is released.
- **Initialisation (fixed):** pools are now set up on the first allocation instead of at load, so a program that never calls `otto_*` can't be aborted by the library under a tight address-space limit. A pool-setup failure on first use still aborts, by design.
- **macOS:** `MAP_CONCEAL` is only a hint (`MAP_NOCACHE`), so concealed memory can appear in core dumps.
- **Fuzzing covers the API, not the option parser or the startup path.** Those are covered by unit tests, and invalid pointers by the abort tests.
- **Cosmetic:** the unknown-option warning still says `MALLOC_OPTIONS` and doesn't name the letter.

## Fuzzing record

All runs used ASan+UBSan (clang 19) on Linux x86_64, with `tests/fuzz_ops.c`.

| Campaign | Option sets | Result |
|----------|-------------|--------|
| First built-in run, 1 and 4 threads, 40 s each | none, C, F, … (stopped about a third of the way in) | Found #1 (zero-size gap) and #5: five crashes, all false aborts in `recallocarray`. The inputs are kept in `tests/regressions/`. |
| Built-in rerun after the fixes | none, C, F, G, J, JJ, S, R, U, CFGJ | Clean. |
| libFuzzer A, 2 workers, 4 min each | none, C, F, G, CFGJ | Clean: about 935k executions, coverage leveling off at 530–560 edges, 3,099-input corpus. Found two harness weaknesses (fixed). |
| libFuzzer B, 2 workers, 3 min each | J, JJ, S, R, U, `<<<<<<`, `>>>>` | Clean. |
| Built-in, 2 threads, 60 s each | `<<<<<<`, `>>>>`, `++++`, `--`, CFGJ, none | Clean. The TSan build of the same driver found #10. |
| Final built-in run, 4 threads, 30 s each | none, C, F, G, J, JJ, S, R, U, CFGJ, `<<<<<<`, `<<<<<`, `>>>>`, `++++`, `--` | Clean. |
| Final libFuzzer, 4 workers, 90 s each, seeded | none, C, F, G, CFGJ, U, `<<<<<`, `++++` | Clean: coverage about 1,330–1,420 edges and 9,000–9,800 features, corpus 4,070 inputs. |
| After lazy init and dlclose release, built-in 15 s (4 threads) and libFuzzer 60 s (4 workers) | all 15 / none, C, U, CFGJ | Clean: libFuzzer coverage about 1,470–1,555 edges and 9,400–10,100 features, corpus 4,382 inputs. |

#6 escaped fuzzing: in normal builds the uninitialised index happened to hold a harmless value. It was found through a gcc warning and confirmed with `-ftrivial-auto-var-init=pattern`, which `make test` now uses for a second run of the unit suite.

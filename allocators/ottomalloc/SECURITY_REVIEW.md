# ottomalloc Security Review

> **Historical.** This review covers the 2010-based port, which has since been replaced by current OpenBSD `malloc.c` (rev 1.303). That code and these fixes are in git under the tag `ottomalloc-2010-fixed`. In the current port:
> - Upstream handles #3, #4, #5, #7, #8, #9, #12 and #13 itself.
> - #6 no longer applies.
> - #2, #10 and #11 are handled in `ottomalloc.c` (`otto_malloc_usable_size`, `pthread_atfork`, `otto_getsize`).
> - **#1 is only partly covered upstream.** With default options, a double free is caught when the pointer leaves the delayed-free list. It is missed if the chunk was handed out again in between. Option `F` catches it immediately.

**Scope:** `ottomalloc_linux.c` (a port of OpenBSD `malloc.c` rev. 1.124, January 2010), `ottomallocheap.h`, `libottomalloc.cpp`, `Makefile`
**Target platform:** FreeBSD 15.1 / amd64 (`arc4random` comes from libc and is out of scope)
**Date:** 2026-11-28

## Summary

| # | Severity | Finding | Status |
|---|----------|---------|--------|
| 1 | High | A double free within the 16-slot delayed-free window is not detected, so two live allocations can share the same memory | Fixed |
| 2 | High | `otto_malloc_usable_size` returns about 2^64 for `malloc(0)`, takes no lock, crashes before init, and counts guard pages as usable | Fixed |
| 3 | Medium | Error messages leak stack memory (including pointers) to stderr because the `readlink` result is never NUL-terminated | Fixed |
| 4 | Medium | `MALLOC_OPTIONS` is honoured in setuid/setgid programs (the `issetugid` check was commented out) | Fixed |
| 5 | Medium | Junk-on-free (`J`/`S`) writes through the pointer before checking it, so `free(interior_ptr)` corrupts the neighbouring chunk | Fixed |
| 6 | Low/Med | `local_memcpy`/`local_memset` use an `int` counter for a `size_t` length, which is undefined behaviour above 2 GiB | Fixed |
| 7 | Low | With option `a`, the allocator keeps going after metadata integrity checks fail and uses the corrupted metadata | Fixed |
| 8 | Low | Unchecked return values: `insert()` in `omalloc_make_chunks`, and `mprotect()` on the guard pages and read-only options page | Fixed |
| 9 | Low | Any pointer into the first page of a 2049–4095-byte allocation is accepted by `free`/`realloc` | Fixed |
| 10 | Low | No `pthread_atfork` handler, so a child forked while the malloc lock is held deadlocks | Fixed |
| 11 | Info | `ottomallocheap.h` declares `otto_getsize()`, which was never defined | Fixed |
| 12 | Medium | Upstream fix (rev 1.141): `find()` matches any pointer in page 0, such as `free((void*)1)`, to an empty slot | Fixed |
| 13 | Low | Upstream fix (rev 1.143): free-page cache offsets use one random nibble and inserts always go to the first free slot, so page reuse is less random | Fixed |

I compiled the original code on Linux (glibc 2.39, which has `arc4random` built in) and confirmed findings 1, 2, 3, 5 and the guard-page part of 2 with test programs. You confirmed finding 3 on the FreeBSD machine (see `testresults.txt`).

---

## Findings

### 1. Double free inside the delayed-free window leads to use-after-free (High)

**Where:** `ofree()`, small-chunk branch (originally lines 1333–1348).

**Problem:** A freed chunk sits in one of 16 random `delayed_chunks[]` slots before it is really freed. Nothing checks whether the pointer is already in that list. `free(a); free(a);` puts `a` into two slots, and the later release of each slot frees `a` twice. If `a` is handed out again by `malloc` between the two releases, the second release frees memory that is in use, and the next `malloc` returns the same address to a second caller.

**Evidence:** With default options (abort turned on), the test program got two live 32-byte allocations at the same address after 18 iterations.

**Fix:** New helpers `validate_chunk()` and `in_delayed_chunks()` run **before** a chunk is junk-filled or delayed. Together they check that:
- the `chunk_info` canary is intact,
- the pointer is aligned to the chunk size and lies within the page's chunk count,
- the chunk isn't already marked free in its bitmap,
- the pointer isn't already in `delayed_chunks[]`.

If any check fails, the allocator reports `double free`, `chunk is already free` or `modified chunk-pointer` straight away. `orealloc()` runs the same checks.

### 2. `otto_malloc_usable_size` is unsafe (High)

**Where:** `otto_malloc_usable_size()` (originally lines 1543–1572).

**Problems:**
- **`malloc(0)` pointers:** the stored size is 0, so `base = p & ~(0-1) = 0` and the function returns `0 - p`, roughly 2^64. A caller that trusts the value overflows the heap. Test result: `usable_size(malloc(0)) = 18446604190757777216`.
- **No `g_pool == NULL` check:** calling it before the first allocation dereferences NULL. The test program crashed with a segfault.
- **No lock:** it can read `d->r` while another thread's `omalloc_grow()` is unmapping that table.
- **Guard pages:** `assert(!mopts.malloc_guard)` is removed by `-DNDEBUG`, so with option `G` the returned size includes the PROT_NONE guard page. Test result: with `G`, writing the reported size segfaulted.
- **No `malloc_func` set:** if this is the first call to report an error, `wrterror` runs `strlen(NULL)`.
- **No pointer checks:** it reports sizes for freed and interior pointers.

**Fix:** The function is rewritten. It now:
- takes the lock and handles recursion like the other entry points,
- returns 0 if the allocator hasn't been initialised,
- validates the pointer (`validate_chunk` / `validate_large` / `in_delayed_chunks`),
- returns 0 for `malloc(0)`,
- for large allocations, returns the bytes from `p` up to the start of the guard page.

### 3. Stack memory leaked in error messages (Medium)

**Where:** `wrterror()` and `malloc_dump1()`.

**Problem:** `progname[255]` was never initialised, and `readlink()` doesn't add a terminating NUL. So `strlen(progname)` read on into leftover stack data, and `writev()` sent it to stderr.
- If `/proc` isn't mounted, `readlink` fails and the whole buffer is uninitialised.
- If `/proc` is mounted, the path comes out followed by garbage.

**Evidence (FreeBSD, your `testresults.txt`):** after `.../ottomalloc/t`, six extra bytes appeared: `08 30 c0 bd 3b 0e`. Read little-endian, that is the user-space address `0x00000e3bbdc03008`. One error message is enough to undermine ASLR.

**Fix:** New `malloc_progname()` helper. On FreeBSD, OpenBSD, NetBSD and macOS it uses `getprogname()`. Elsewhere it calls `readlink` with `len - 1` and always NUL-terminates. `wrterror` also uses `""` if `malloc_func` is NULL.

### 4. `MALLOC_OPTIONS` honoured in setuid programs (Medium)

**Where:** `omalloc_init()`, option parsing case 1.

**Problem:** The `issetugid()` check was commented out. Anyone running a setuid binary could set `MALLOC_OPTIONS=a`, which turns heap-corruption checks into warnings (see #7), or change the cache, guard and junk settings.

**Fix:** New `malloc_issetugid()` helper. It calls `issetugid()` on BSD and `getauxval(AT_SECURE)` on Linux. When it reports set-ID, the environment is ignored.

**Test:** A setuid test binary run as `nobody` with `MALLOC_OPTIONS=a` now aborts on a double free. The same binary without the setuid bit honours `a`.

### 5. Junk-on-free writes through an unchecked pointer (Medium)

**Where:** `ofree()`, small-chunk branch.

**Problem:** With `J` or `S`, `memset(p, 0xdf, chunk_size)` ran before anything checked `p`. `free(a+8)` on a 16-byte chunk overwrote 8 bytes of the next chunk. The bad pointer was only noticed later, when it left the delayed list.

**Evidence:** The neighbouring chunk's first byte went from 0x42 to 0xdf.

**Fix:** Covered by the checks in #1, which now run before the junk fill. After the fix, the neighbour stays at 0x42 and `modified chunk-pointer` is reported straight away.

### 6. Signed loop counters in `local_memcpy` / `local_memset` (Low/Medium)

**Problem:** The loop counter was an `int` compared against a `size_t` length. For lengths over `INT_MAX` that's signed overflow, which is undefined behaviour. Depending on how the compiler handles it, a large `realloc` copy could be silently cut short or write out of bounds. In the original `.so`, clang turned the memset loop into a libc `memset` call but left the memcpy loop as a loop, so the behaviour depended on the optimizer.

**Fix:** The counter is now `size_t`.

### 7. Continuing after metadata corruption (Low)

**Problem:** With `a`, `wrterror` returns after `internal struct corrupt` or `chunk info corrupted`, and the code goes on using the corrupted structures (for example, `free_bytes` writes through a `chunk_info` whose canary failed).

**Fix:** New `wrtfatal()`, which always aborts. A `CHECK_DIR()` macro replaces the three copies of the `dir_info` canary check. `chunk info corrupted`, `chunk overflow` and `pp & bits` are now fatal too. Errors about the caller's pointers (bogus pointer, double free) still follow the `a`/`A` setting.

**Behaviour change:** `a` no longer makes integrity-check failures non-fatal.

### 8. Unchecked return values (Low)

**Fix:**
- `omalloc_make_chunks()` now checks `insert()`. If it fails, it restores RW protection on a malloc(0) page, returns the page and the `chunk_info`, and returns NULL. Before, it handed out chunks that `free()` could never find.
- In `omalloc_init()`, if `mprotect` can't make the `dir_info` guard pages PROT_NONE, initialisation fails.
- Failing to write-protect `malloc_readonly` is now reported (and aborts by default).

### 9. Interior pointers accepted for "moved" large allocations (Low)

**Problem:** For allocations of 2049–4095 bytes (shifted towards the end of the page by `malloc_move`), the original code accepted any pointer into the page and freed the whole region. The check for this had been left disabled under `#if notyetbecause_of_realloc`.

**Fix:** New `validate_large()`. It accepts either the page start (which an in-place realloc can produce) or the exact shifted address recomputed from the stored size. It's used by `ofree`, `orealloc` and `otto_malloc_usable_size`.

### 10. Fork safety (Low)

**Problem:** A child forked while another thread held `_malloclock` inherited the lock locked, and its first allocation deadlocked.

**Fix:** `pthread_atfork` handlers that hold the lock across `fork()`. They are registered from a constructor (not under the malloc lock), so any allocation `pthread_atfork` does itself can't deadlock.

### 11. Missing `otto_getsize` (Info)

`ottomallocheap.h` declares `otto_getsize()` but nothing defined it. It is now a wrapper around `otto_malloc_usable_size()`.

Also note: the Makefile never compiles `libottomalloc.cpp`, so the `.so` exports only the `otto_*` functions. It doesn't replace `malloc`/`free`.

### 12. Pointers in page 0 match empty hash slots (Medium, upstream rev 1.141)

**Where:** `find()`.

**Problem:** `MASK_POINTER(p)` turns any pointer below 4096 into NULL, and the probe loop stops at an empty slot, whose `p` is also NULL. So `find()` returns an **empty** slot as if it matched.
- In the original code, `free((void*)1)` returned without any error. The pointer went into the delayed list, and NULL `chunk_info` was dereferenced later.
- `otto_malloc_usable_size((void*)1)` returned `SIZE_MAX`.
- With my first round of fixes, the new pointer checks dereferenced that NULL straight away and crashed with a segfault.

OpenBSD fixed this in rev 1.141 (2012-02-29). Its commit message says the change makes `free((void*)1)` report a bogus pointer instead of segfaulting.

**Fix:** The upstream one-liner: `return (q == p && r != NULL) ? &d->r[index] : NULL;`. `free`, `realloc` and `usable_size` on `(void*)1` and `(void*)0xfff` now report `bogus pointer`, and abort by default.

### 13. Free-page cache randomization (Low, upstream rev 1.143)

**Problem:** `map()` and `unmap()` choose a random starting slot with `getrnibble()`, which gives only 0–15, while the cache has 64 slots by default and up to 256. Also, `unmap()` always put freed regions into the *first* empty slot. Which cached page gets reused next is therefore more predictable than intended, which helps an attacker arrange heap layout.

OpenBSD fixed both in rev 1.143 (2012-06-20). As far as I can tell from the commit list, the expression it used, `getrnibble() + getrnibble() << 4`, has a precedence bug, and a 2012-12-22 commit fixes "a bug in random offset introduced in rev 1.143".

**Fix:** `offset = getrnibble() | (getrnibble() << 4)` (8 bits, which covers the 256-slot maximum), and `unmap()` now uses the same offset when inserting.

---

## Comparison with OpenBSD history and CVEs

This file comes from OpenBSD `malloc.c` rev 1.124 (2010-01-13). I looked for CVEs, OpenBSD errata, and upstream bug fixes made after that revision.

**CVEs:** I found **no CVE assigned to OpenBSD's userland malloc (otto-malloc) itself**. The OpenBSD errata I checked (5.8 and 5.9) list a malloc-related issue only in the kernel's `malloc(9)`/amap code, which is unrelated. The nearest public case is **CVE-2023-25136** (an OpenSSH double free). Qualys tried to exploit it against OpenBSD's malloc, and the allocator's double-free handling was what made that work possible or not. Finding #1 is that class of issue.

**Upstream fixes after rev 1.124 that apply to this code:**

| Upstream change | Applies here? | Action |
|---|---|---|
| rev 1.141 (2012-02-29): `find()` NULL-slot match, so `free((void*)1)` no longer crashes | Yes | Fixed as #12 |
| rev 1.143 (2012-06-20): cache offset needs two nibbles; use the offset on insert too | Yes | Fixed as #13 (without the later precedence bug) |
| 2012-06-22: "two changes which should improve realloc", including a `zapcacheregion` fix | Same code exists | Reviewed, not changed. Here the cheap-realloc path uses an mmap *hint* without `MAP_FIXED`, so an overlapping cached region makes mmap fail over to another address instead of being overwritten. It's a performance issue, not a memory-safety one. I couldn't read the full upstream commit message. |
| 2014-05-01: "nibbles aren't enough random, use bytes" (chunk selection) | Yes, `getrnibble() % bp->free` only chooses among the first 16 free chunks | Not applied (hardening only). Worth adding if you want stronger chunk randomization. |
| 2014-05-18: chunk index code factored out and used for checks | Same idea | Covered by `validate_chunk()` (#1, #5) |
| 2015-12-30 (two commits): avoid a NULL dereference / "bad things" after `wrterror` when abort is disabled | Same class | Covered by #7 and #12. I couldn't read these commits in full. |
| 2016-08-17: "wrterror() is fatal" | Same class | Partly adopted: integrity failures are always fatal (#7). Errors about bad caller pointers still follow `a`. |
| 2017-09-11 / 2017-09-23: check double free before canary; delayed free made mandatory; `F` does an extensive double-free check | Yes | Covered by #1 (the delayed-slot scan always runs) |
| 2018-11: `malloc_usable_size()` deleted upstream as "considered harmful" | Yes | #2 hardened it. Consider removing it, as upstream did. |
| 2012-11 `U` option, 2016 chunk canaries (`C`), 2023 multi-page chunk randomization | Not present | Feature additions, not fixes. Out of scope. |

I also checked Tor's `OpenBSD_malloc_Linux.c`, a well-known Linux port of OpenBSD malloc. Its 2012 fixes (bug 6379: an `int` holding a `size_t`) are against the older phkmalloc-based code, and don't map to lines in this file.

---

## Verification (patched build)

| Test | Before | After |
|------|--------|-------|
| `usable_size(malloc(0))` | 18446604190757777216 | 0 |
| `usable_size` before init | SIGSEGV | returns 0 |
| Double free then churn (default) | two live allocations share memory | `double free`, abort |
| Double free then churn (`a`) | two live allocations share memory | `double free` reported, no duplicate |
| `free(a+8)` with `J` | neighbour overwritten | `modified chunk-pointer`, neighbour intact |
| Error message with `readlink` failing | stack bytes leaked | clean output |
| Write full usable size with `G` | SIGSEGV | ok |
| setuid + `MALLOC_OPTIONS=a` | honoured | ignored |
| `free((void*)1)` / `realloc((void*)1)` (`a`) | silently accepted | `bogus pointer` |
| `usable_size((void*)1)` | SIZE_MAX | 0 + `bogus pointer` |

**Regression stress test:** 4 threads × 60,000 random malloc/calloc/realloc/free operations, with sizes of 0–70,000 bytes. Every live block's contents are checked, `calloc` memory is checked to be zeroed, `usable_size >= requested` is checked, and the program forks 20 times during the run. It passed under `MALLOC_OPTIONS` = (none), `J`, `Z`, `G`, `F`, `S`, `R`, `>>`, `<<<<<<<`, `H`, `P`, `p`, `GJ`.

## Files

- `ottomalloc_linux.c`: the patched source. Every change is marked with a `SECURITY FIX (#n)` comment.
- `ottomalloc_linux.c.orig`: the original, unchanged.
- `ottomalloc-security-fixes.patch`: unified diff from the original to the patched version.

To rebuild, run `make phk` as before. No Makefile changes are needed.

## Platform requirements

- **`arc4random(3)` comes from the platform's libc. There is no bundled copy.** It's available on FreeBSD, OpenBSD, NetBSD, macOS, Cygwin (newlib) and glibc 2.36 or later. Older glibc now stops at compile time with a clear `#error`. The `arc4random.c` build lines are gone from the Makefile, and `arc4random.c.og` and `libc_private.h` (which only served that file) can be deleted.
- **Cygwin:** if `MADV_DONTNEED`/`MADV_NORMAL` aren't defined, `madvise` becomes a no-op, so option `H` does nothing. Cygwin's mmap works in 64 KiB units, while this allocator assumes 4 KiB pages. Expect it to work, but test the guard-page (`G`) and realloc-shrink paths there before relying on them.
- Native Windows is not supported.

## Not addressed (by design / out of scope)

- `arc4random`: out of scope as agreed.
- The `chunk_info` metadata still lives in ordinary mmap'd pages with no guard pages. That's how the upstream design works. Later OpenBSD revisions made further hardening changes that are worth comparing against.
- `MALLOC_STATS` code (`malloc_exit` writes `malloc.out` in the current directory). It's compiled out by default.

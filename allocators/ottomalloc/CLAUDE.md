# ottomalloc: project context and handoff

This file was written at the end of a Claude session on 2026-11-28, to carry its context into Claude Code.

## What this is
- `ottomalloc_linux.c` is a port of OpenBSD `malloc.c` rev 1.124 (2010). It came from `emeryberger/Malloc-Implementations` (`allocators/ottomalloc`).
- It exports only `otto_malloc`, `otto_free`, `otto_realloc`, `otto_calloc`, `otto_malloc_usable_size` and `otto_getsize`. It does **not** replace libc `malloc`, and FreeBSD's jemalloc keeps running alongside it.
- The heaplayers C++ wrapper (`libottomalloc.cpp`, `ottomallocheap.h`) is **not** built by the Makefile.
- The owner plans to fork the upstream repo on their own GitHub account.

## Machines
- **Target:** FreeBSD 15.1 amd64. Build there with `make phk` (clang).
- **Editing machine:** LMDE (Linux Mint) in VirtualBox, `~/dev/Malloc-implementations/allocators/ottomalloc`.
- Claude could not run commands on FreeBSD. The workflow was: Claude writes test files, the user runs them on FreeBSD and saves the output to `testresults*.txt`.
- The same source also builds and tests on Linux with glibc 2.36 or later.

## Current state (done)
- Security review and fixes for 13 findings. See `SECURITY_REVIEW.md` for details, evidence and verification. Every code change is marked `SECURITY FIX (#n)`.
- The original source is kept as `ottomalloc_linux.c.orig`, with a unified diff in `ottomalloc-security-fixes.patch`. Once the fork has history, git replaces both.
- `arc4random` now comes from the platform libc (FreeBSD, OpenBSD, NetBSD, macOS, Cygwin, glibc 2.36+). Older glibc gets an `#error`.
- Confirmed on FreeBSD: the readlink stack leak (#3) was real (`testresults.txt` leaked the pointer `0x00000e3bbdc03008`). After the fix the output is clean (`testresults2.txt`).
- The tests are in `tests/`; see `tests/README.md`.

## Pending manual steps (remote tools couldn't do these)
1. In the `Makefile`, delete the two commented-out lines mentioning `arc4random.c` / `arc4random.o`. The Makefile was write-protected for the remote tools.
2. Delete `arc4random.c.og` and `libc_private.h`. Nothing uses them anymore.
3. Fork on GitHub, then commit in this order: (a) the source exactly as upstream has it, (b) the security fixes plus `SECURITY_REVIEW.md` plus `tests/`, (c) the arc4random cleanup. Don't commit `.o`, `.so` or `testresults*.txt`.
4. Not yet verified on FreeBSD: the `issetugid()` path. Make `tests/suid.c` setuid root and run it as a normal user with `MALLOC_OPTIONS=a`; it should still abort on the double free.

## Behaviour changes from the fixes (callers should know)
- Integrity-check failures (canary or `chunk_info` corruption) now **always abort**, even with option `a`.
- `otto_malloc_usable_size` takes the malloc lock, returns 0 for invalid or freed pointers, returns 0 for `malloc(0)`, and excludes guard pages.
- `MALLOC_OPTIONS` is ignored in setuid/setgid processes.
- Double frees and misaligned or interior pointers are caught immediately at `free`/`realloc`, instead of later when the pointer leaves the delayed-free list.

## Possible next project: port current OpenBSD malloc (rev 1.297) into ottomalloc
This was scoped but not started. The estimate was about 1 day to port and about 1 day to test. Plan:
- Keep upstream `malloc.c` close to unmodified, rename the public functions to `otto_*` with a prefix header, and add `otto_glue.c` (pthread_atfork handlers, plus `otto_malloc_usable_size`/`otto_getsize` rewritten to be aware of chunk canaries, because upstream deleted `malloc_usable_size`).
- Replacements needed:
  - `_MALLOC_LOCK(n)` becomes an array of `pthread_mutex_t`. That's fine here because this library doesn't interpose libc malloc.
  - `TIB_GET()->tib_tid` becomes `pthread_getthreadid_np()`.
  - Always start in multi-pool mode.
  - `sysctl vm.malloc_conf` becomes `/etc/ottomalloc.conf`, and use the `OTTO_MALLOC_OPTIONS` env var to avoid clashing with jemalloc. Rename the exported global to `otto_malloc_options`.
  - `mimmutable()` becomes a no-op (no FreeBSD equivalent).
  - `MAP_CONCEAL` becomes `MAP_NOCORE`, and `__MAP_NOREPLACE` becomes `MAP_FIXED|MAP_EXCL`.
  - `DEF_*`, `PROTO_NORMAL`, `.openbsd.mutable` and `uvm/uvmexp.h` become stand-ins.
  - Leave `MALLOC_STATS` off at first.
- Build with `-fvisibility=hidden` so only `otto_*` is exported.
- Open decisions:
  - Keep Linux buildable?
  - Keep the 2010 version alongside (for example `allocators/ottomalloc-current/` or a branch) so the two can be benchmarked?
  - Accept losing non-fatal mode (`a`)?
- The user has to supply OpenBSD `lib/libc/stdlib/malloc.c`, because the sandbox had no network access.
- Upstream changes since 1.124 that are still not applied: byte-based chunk randomization (2014). The current upstream already includes it.
- A separate `LD_PRELOAD` replacement for FreeBSD libc malloc was also scoped. It's harder: it needs umtx-based locks that never allocate, and it must cover jemalloc's whole API (`mallocx`, `mallctl`, and others) plus `malloc_usable_size`, `memalign`, `valloc` and `reallocf`.

## Conventions
- Keep the ISC and Beerware license headers. When importing newer OpenBSD code, keep its copyright lines.
- The user doesn't care about native Windows. Cygwin is "nice to have": madvise becomes a no-op, and 64 KiB mmap granularity needs testing.

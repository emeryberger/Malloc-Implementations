# ottomalloc

The current OpenBSD `malloc(3)` (Otto Moerbeek's allocator), packaged as a library for other systems. It runs **alongside** the system allocator: it exports `otto_malloc()`, `otto_free()` and friends, and never replaces `malloc`.

- Source: [`allocators/ottomalloc`](allocators/ottomalloc). Upstream `lib/libc/stdlib/malloc.c` is in `openbsd/malloc.c`, with bug fixes marked `OTTO FIX (#n)`. The same fixes are in [`openbsd/patches/ottomalloc-fixes.patch`](allocators/ottomalloc/openbsd/patches/ottomalloc-fixes.patch) against the pristine upstream file. All porting code is in `ottomalloc.c` and `compat/`.
- Security: [`SECURITY_REVIEW.md`](allocators/ottomalloc/SECURITY_REVIEW.md) lists the findings and fixes, and describes how the code was tested.
- API: [`ottomalloc.h`](allocators/ottomalloc/ottomalloc.h).
- Targets: FreeBSD and Linux on x86_64 and aarch64. Other OpenBSD architectures, macOS, NetBSD and Cygwin are best-effort.

## Build

```sh
cd allocators/ottomalloc
make            # libottomalloc.a, libottomalloc.so
make test                     # unit tests, regression replays
make fuzz CC=clang            # op-sequence fuzzer under ASan+UBSan
make fuzz-libfuzzer CC=clang  # coverage-guided fuzzing
make tsan CC=clang            # data races under ThreadSanitizer
```

You need a C11 compiler, a make that supports `!=` (BSD make, or GNU make 4.0 or later), and a libc with `arc4random(3)` (the BSDs, macOS, glibc 2.36 or later).

The library is compiled for one page size, and that page size must equal the running kernel's. aarch64 kernels use 4 KiB, 16 KiB (for example Raspberry Pi 5 and Apple hardware) or 64 KiB pages. The Makefile detects the build machine's page size. When cross-compiling, pass it: `make OTTO_PAGE_SHIFT=14` (16 KiB). A mismatched build refuses to start.

## Options

The option letters are OpenBSD's (see its `malloc(3)`), read from:
1. the first line of `/etc/ottomalloc.conf` (OpenBSD: the `vm.malloc_conf` sysctl),
2. `OTTO_MALLOC_OPTIONS`, which is ignored in set-user-ID and set-group-ID programs (`MALLOC_OPTIONS` is left to the system allocator),
3. `const char *const otto_malloc_options = "...";` defined in the program.

Every detected error is fatal: the library prints a diagnostic and calls `abort()`.

## Acknowledgements

Special thanks to:

- **[Emery Berger](http://www.cs.umass.edu/~emery)**, whose [Malloc-Implementations](https://github.com/emeryberger/Malloc-Implementations) collection this fork started from, including the original ottomalloc port.
- **Otto Moerbeek**, who wrote most of OpenBSD's malloc, the allocator this library packages (hence the name). The other copyright holders named in `malloc.c` contributed too: Matthew Dempsky, Damien Miller, and Poul-Henning Kamp, whose phkmalloc it grew out of.

## History

This repository is a fork of [emeryberger/Malloc-Implementations](https://github.com/emeryberger/Malloc-Implementations), trimmed to ottomalloc. The previous 2010-era port (OpenBSD `malloc.c` rev 1.124) and its security fixes are tagged `ottomalloc-2010-fixed`.

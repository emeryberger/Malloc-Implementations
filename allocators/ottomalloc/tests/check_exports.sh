#!/bin/sh
# The shared library must export the otto_* API and nothing else: in
# particular not malloc/free, so it never replaces the system allocator.
lib=${1:-libottomalloc.so}

expected="otto_aligned_alloc otto_calloc otto_calloc_conceal otto_free
otto_freezero otto_getsize otto_malloc otto_malloc_conceal
otto_malloc_options otto_malloc_usable_size otto_posix_memalign
otto_realloc otto_recallocarray"

# defined, global symbols in the dynamic symbol table (text or data)
actual=$(nm -D --defined-only "$lib" 2>/dev/null | awk '$2 ~ /^[A-Z]$/ && $2 != "U" { print $3 }' |
    grep -v -e '^_init$' -e '^_fini$' -e '^_edata$' -e '^_end$' -e '^__bss_start$' |
    sort | tr '\n' ' ')
want=$(echo $expected | tr ' ' '\n' | sort | tr '\n' ' ')

if [ "$actual" = "$want" ]; then
	printf '%-24s ok\n' check_exports
	exit 0
fi
printf '%-24s FAIL\n' check_exports
echo "    expected: $want"
echo "    actual:   $actual"
exit 1

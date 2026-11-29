#!/bin/sh
# Print log2 of this machine's page size: the OTTO_PAGE_SHIFT that a native
# build needs.  With "wrong", print a different, still valid, shift (used by
# the test that checks a mismatched build refuses to run).
p=$(getconf PAGESIZE 2>/dev/null || getconf PAGE_SIZE 2>/dev/null || echo 4096)
s=0
while [ "$p" -gt 1 ]; do
	p=$((p / 2))
	s=$((s + 1))
done
if [ "$1" = wrong ]; then
	if [ "$s" -eq 12 ]; then s=13; else s=12; fi
fi
echo "$s"

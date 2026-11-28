#include <stdio.h>
#include <string.h>
#include <sys/types.h>
void *otto_malloc(size_t); void otto_free(void*);
/* Simulate FreeBSD, where /proc/self/exe normally doesn't exist */
ssize_t readlink(const char *p, char *b, size_t n){ return -1; }
__attribute__((noinline)) static void dirty(void){ volatile char s[65536]; memset((char*)s,'S',sizeof s); }
int main(void){ otto_malloc(1); dirty(); otto_free((void*)0x12345000); return 0; }

#include <stdio.h>
#include <string.h>
void *otto_malloc(size_t); size_t otto_malloc_usable_size(void*); void otto_free(void*);
int main(void){ for(size_t n=2049;n<70000;n+=997){ char*p=otto_malloc(n); size_t u=otto_malloc_usable_size(p); memset(p,1,u); otto_free(p);} puts("guard ok: wrote full usable size without touching guard pages"); }

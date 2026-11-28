#include <stdio.h>
void *otto_malloc(size_t); void otto_free(void*);
int main(void){ void*a=otto_malloc(32); otto_free(a); otto_free(a); puts("survived double free => MALLOC_OPTIONS=a was honoured"); return 0; }

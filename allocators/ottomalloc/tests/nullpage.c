#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void *otto_malloc(size_t); void otto_free(void*); void *otto_realloc(void*,size_t); size_t otto_malloc_usable_size(void*);
int main(int c,char**v){ otto_free(otto_malloc(8)); /* init */
  void *bad=(void*)(uintptr_t)strtoul(v[2],0,0);
  if(!strcmp(v[1],"free")) otto_free(bad);
  else if(!strcmp(v[1],"realloc")) otto_realloc(bad,10);
  else printf("usable=%zu\n",otto_malloc_usable_size(bad));
  puts("returned"); return 0; }

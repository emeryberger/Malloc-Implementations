#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void *otto_malloc(size_t); void otto_free(void*); void *otto_realloc(void*,size_t);
size_t otto_malloc_usable_size(void*);
int main(int argc,char**argv){
  if(argc>1 && !strcmp(argv[1],"usable0")){
    void *p=otto_malloc(0);
    printf("p=%p usable_size(malloc(0))=%zu (0x%zx)\n",p,otto_malloc_usable_size(p),otto_malloc_usable_size(p));
  } else if(argc>1 && !strcmp(argv[1],"nullpool")){
    printf("calling usable_size before init\n"); fflush(stdout);
    otto_malloc_usable_size((void*)0x1000);
  } else if(argc>1 && !strcmp(argv[1],"dfree")){
    /* double free inside delay window, then reuse */
    char *a=otto_malloc(32); otto_free(a); otto_free(a);
    int hits=0;
    for(int i=0;i<2000;i++){ char *b=otto_malloc(32); char *c=otto_malloc(32); if(b==c) {hits++;} }
    printf("same pointer returned twice by live mallocs: %d times\n",hits);
  } else if(argc>1 && !strcmp(argv[1],"badfree")){
    char *a=otto_malloc(32); otto_free(a+5); puts("free(a+5) returned without abort");
  }
  return 0;
}

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void *otto_malloc(size_t); void otto_free(void*);
size_t otto_malloc_usable_size(void*);
int main(int argc,char**argv){
  if(!strcmp(argv[1],"dfree")){
    char *a=otto_malloc(32); otto_free(a); otto_free(a);
    /* churn frees through the delay slots while keeping everything live */
    static char *live[4000]; int n=0;
    for(int i=0;i<4000;i++){
      char *t=otto_malloc(32); otto_free(t);   /* pushes delayed slots */
      live[n++]=otto_malloc(32);
      for(int j=0;j<n-1;j++) if(live[j]==live[n-1]){ printf("UAF: two live allocations share %p (iter %d)\n",live[j],i); return 0;}
    }
    puts("no duplicate seen");
  } else if(!strcmp(argv[1],"junkoverflow")){
    char *a=otto_malloc(16), *b=NULL;
    /* find neighbour */
    for(int i=0;i<200;i++){ char*t=otto_malloc(16); if(t==a+16){b=t;break;} }
    if(!b){puts("no neighbour");return 0;}
    memset(b,'B',16);
    otto_free(a+8);   /* bogus interior pointer, MALLOC_OPTIONS=J */
    printf("neighbour first byte after free(a+8): 0x%02x (was 0x42)\n",(unsigned char)b[0]);
  }
  return 0;
}

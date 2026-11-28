#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/wait.h>
void *otto_malloc(size_t); void otto_free(void*); void *otto_realloc(void*,size_t);
void *otto_calloc(size_t,size_t); size_t otto_malloc_usable_size(void*);
#define N 512
static unsigned rnd(unsigned *s){ *s = *s*1103515245u+12345u; return *s>>8; }
static size_t pick(unsigned *s){ switch(rnd(s)%4){case 0:return rnd(s)%17; case 1:return rnd(s)%2048; case 2:return 2049+rnd(s)%2047; default:return rnd(s)%70000;} }
static void fill(unsigned char*p,size_t n,unsigned char t){ for(size_t i=0;i<n;i++) p[i]=t+i; }
static int check(unsigned char*p,size_t n,unsigned char t){ for(size_t i=0;i<n;i++) if(p[i]!=(unsigned char)(t+i)) return 0; return 1; }
static void *worker(void *arg){
  unsigned s=(unsigned)(uintptr_t)arg; unsigned char *p[N]={0}; size_t sz[N]={0}; unsigned char tag[N]={0};
  for(int it=0;it<60000;it++){
    int k=rnd(&s)%N;
    if(p[k]){ if(!check(p[k],sz[k],tag[k])){fprintf(stderr,"CORRUPTION\n");abort();}
      size_t u=otto_malloc_usable_size(p[k]); if(u<sz[k]){fprintf(stderr,"usable %zu < %zu\n",u,sz[k]);abort();}
      switch(rnd(&s)%3){
        case 0: otto_free(p[k]); p[k]=0; break;
        case 1: { size_t n=pick(&s); unsigned char*q=otto_realloc(p[k],n); if(!q&&n){abort();}
                  size_t m=n<sz[k]?n:sz[k]; if(q&&!check(q,m,tag[k])){fprintf(stderr,"REALLOC LOST DATA\n");abort();}
                  p[k]=q; sz[k]=n; tag[k]=rnd(&s); if(q) fill(q,n,tag[k]); break; }
        default: break;
      }
    } else {
      size_t n=pick(&s);
      if(rnd(&s)&1){ p[k]=otto_malloc(n); }
      else { p[k]=otto_calloc(1,n); for(size_t i=0;i<n;i++) if(p[k][i]){fprintf(stderr,"calloc not zero\n");abort();} }
      sz[k]=n; tag[k]=rnd(&s); fill(p[k],n,tag[k]);
    }
  }
  for(int k=0;k<N;k++) otto_free(p[k]);
  return 0;
}
int main(void){
  pthread_t t[4]; for(int i=0;i<4;i++) pthread_create(&t[i],0,worker,(void*)(uintptr_t)(i*7919+1));
  /* fork while other threads are allocating: child must not deadlock */
  for(int f=0;f<20;f++){ pid_t c=fork(); if(c==0){ void*x=otto_malloc(100); otto_free(x); _exit(0);} int st; waitpid(c,&st,0); if(!WIFEXITED(st)){puts("fork child failed");return 1;} }
  for(int i=0;i<4;i++) pthread_join(t[i],0);
  puts("ok"); return 0;
}

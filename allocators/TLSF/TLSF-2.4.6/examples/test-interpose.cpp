// Run with libtlsf preloaded: checks that TLSF is really serving malloc, then
// exercises it from several threads.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#ifdef __APPLE__
#include <malloc/malloc.h>
#define usable malloc_size
#else
#include <malloc.h>
#define usable malloc_usable_size
#endif

#define CHECK(x) do { if (!(x)) { fprintf (stderr, "FAILED, line %d: %s\n", __LINE__, #x); _exit (1); } } while (0)

static void churn (unsigned seed) {
  struct Obj { unsigned char * p; size_t n; };
  std::vector<Obj> v (1000, Obj {nullptr, 0});
  for (int i = 0; i < 200000; i++) {
    size_t j = rand_r (&seed) % v.size();
    Obj & o = v[j];
    unsigned char tag = (unsigned char) j;
    if (o.p) CHECK (o.p[0] == tag && o.p[o.n - 1] == tag);
    size_t n = 1 + rand_r (&seed) % 3000;
    if (o.p && rand_r (&seed) % 2) {
      o.p = (unsigned char *) realloc (o.p, n);
      CHECK (o.p && o.p[0] == tag);
    } else {
      free (o.p);
      if (rand_r (&seed) % 4) {
        o.p = (unsigned char *) malloc (n);
      } else {
        size_t align = (size_t) 16 << (rand_r (&seed) % 9);
        void * p = nullptr;
        CHECK (posix_memalign (&p, align, n) == 0 && (uintptr_t) p % align == 0);
        o.p = (unsigned char *) p;
      }
      CHECK (o.p);
    }
    size_t u = usable (o.p);
    CHECK (u >= n && u % 8 == 0);
    memset (o.p, tag, u);
    o.n = n;
  }
  for (auto & o : v) free (o.p);
}

int main() {
  // TLSF refuses requests this large, while the system allocators serve them.
  volatile size_t huge = (size_t) 1100 << 20;
  void * volatile p = malloc (huge);
  CHECK (!p);

  std::vector<std::thread> threads;
  for (unsigned i = 0; i < 4; i++) threads.emplace_back (churn, i + 1);

  // Fork while the other threads are allocating.
  for (int i = 0; i < 20; i++) {
    pid_t pid = fork();
    CHECK (pid >= 0);
    if (pid == 0) {
      void * volatile q = malloc (100);
      free (q);
      _exit (q ? 0 : 1);
    }
    int status;
    CHECK (waitpid (pid, &status, 0) == pid && status == 0);
  }

  for (auto & t : threads) t.join();
  puts ("OK");
}

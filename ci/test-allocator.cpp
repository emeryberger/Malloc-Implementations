// Exercises whichever allocator is preloaded into this process.
//
//   test-allocator [library [options]]
//
//   --max-align=N   do not ask for alignments above N
//   --no-aligned-alloc  do not use aligned_alloc
//   --no-fork       do not fork while other threads are allocating
//   --no-huge       do not check that absurdly large requests return NULL
//
// The options exist to work around known bugs; see ci/test.sh.
//
// With a library, first checks that the named library is really the one
// serving malloc: a preloaded library that fails to take over malloc would
// otherwise pass every test on the strength of the system allocator.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include <dlfcn.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

#define CHECK(x)                                                       \
  do {                                                                 \
    if (!(x)) {                                                        \
      fprintf(stderr, "FAILED, line %d: %s\n", __LINE__, #x);          \
      _exit(1);                                                        \
    }                                                                  \
  } while (0)

// Keeps the compiler from removing or folding allocations.
template <typename T> static T *opaque(T *p) {
  asm volatile("" : "+r"(p) : : "memory");
  return p;
}

static size_t usable_size(void *p) {
#ifdef __APPLE__
  // Allocators that are linked in rather than interposed provide this.
  static auto f = (size_t(*)(void *))dlsym(RTLD_DEFAULT, "malloc_usable_size");
  return f ? f(p) : malloc_size(p);
#else
  return malloc_usable_size(p);
#endif
}

// std::thread allocates in this program but frees in the C++ library, which can
// use a different allocator when ours is linked in rather than interposed.
class Threads {
public:
  void start(std::function<void()> f) {
    pthread_t id;
    CHECK(!pthread_create(&id, nullptr, run, new std::function<void()>(f)));
    ids.push_back(id);
  }
  void join() {
    for (pthread_t id : ids)
      CHECK(!pthread_join(id, nullptr));
    ids.clear();
  }

private:
  static void *run(void *p) {
    auto f = (std::function<void()> *)p;
    (*f)();
    delete f;
    return nullptr;
  }
  std::vector<pthread_t> ids;
};

static const char *baseName(const char *path) {
  const char *slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

static void checkInterposed(const char *library, bool alignedAlloc) {
#ifdef __APPLE__
  (void)alignedAlloc;
  bool loaded = false;
  for (uint32_t i = 0; i < _dyld_image_count(); i++)
    loaded |= !strcmp(baseName(_dyld_get_image_name(i)), baseName(library));
  CHECK(loaded);
  // The system allocator tags its memory with the VM_MEMORY_MALLOC* tags.
  for (size_t size : {16, 100, 5000, 100000}) {
    void *p = opaque(malloc(size));
    CHECK(p);
    memset(p, 1, size);
    mach_vm_address_t address = (mach_vm_address_t)p;
    mach_vm_size_t length = 0;
    natural_t depth = 100;
    vm_region_submap_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
    CHECK(mach_vm_region_recurse(mach_task_self(), &address, &length, &depth,
                                 (vm_region_recurse_info_t)&info,
                                 &count) == KERN_SUCCESS);
    bool system = (info.user_tag >= VM_MEMORY_MALLOC &&
                   info.user_tag <= VM_MEMORY_MALLOC_LARGE_REUSED &&
                   info.user_tag != VM_MEMORY_SBRK) ||
                  info.user_tag == VM_MEMORY_MALLOC_NANO;
    CHECK(!system);
    free(p);
  }
#else
  for (const char *name : {"malloc", "free", "calloc", "realloc",
                           "posix_memalign", "aligned_alloc"}) {
    if (!alignedAlloc && !strcmp(name, "aligned_alloc"))
      continue;
    Dl_info info;
    void *symbol = dlsym(RTLD_DEFAULT, name);
    CHECK(symbol && dladdr(symbol, &info) && info.dli_fname);
    if (strcmp(baseName(info.dli_fname), baseName(library))) {
      fprintf(stderr, "FAILED: %s comes from %s, not %s\n", name,
              info.dli_fname, library);
      _exit(1);
    }
  }
#endif
}

static void checkBasics(bool huge) {
  free(nullptr);
  free(opaque(malloc(0)));

  for (size_t size = 1; size <= (size_t)64 << 20; size = size * 3 / 2 + 1) {
    unsigned char *p = opaque((unsigned char *)malloc(size));
    CHECK(p && (uintptr_t)p % (size >= 16 ? 16 : 8) == 0);
    CHECK(usable_size(p) >= size);
    memset(p, 0xa5, size);
    CHECK(p[0] == 0xa5 && p[size - 1] == 0xa5);
    free(p);

    // Likely to reuse the memory just dirtied.
    p = opaque((unsigned char *)calloc(1, size));
    CHECK(p);
    for (size_t i = 0; i < size; i++)
      CHECK(p[i] == 0);
    free(p);
  }

  // Impossible requests fail cleanly.
  volatile size_t half = SIZE_MAX / 2;
  CHECK(!opaque(calloc(half, 4)));
  if (huge)
    CHECK(!opaque(malloc(half)));

  unsigned char *p = opaque((unsigned char *)malloc(1));
  CHECK(p);
  p[0] = 0;
  size_t old = 1;
  for (size_t size : {100, 5000, 40, 300000, 5000000, 1000, 17}) {
    p = opaque((unsigned char *)realloc(p, size));
    CHECK(p);
    for (size_t i = 0; i < old && i < size; i++)
      CHECK(p[i] == (unsigned char)i);
    for (size_t i = 0; i < size; i++)
      p[i] = (unsigned char)i;
    old = size;
  }
  free(p);
}

static void checkAlignment(size_t maxAlign, bool alignedAlloc) {
  for (size_t align = sizeof(void *); align <= maxAlign; align *= 2) {
    std::vector<void *> held;
    for (size_t size : {1, 24, 100, 4096, 10000, 200000}) {
      void *p = nullptr;
      CHECK(posix_memalign(&p, align, size) == 0);
      CHECK(p && (uintptr_t)p % align == 0);
      memset(p, 1, size);
      held.push_back(p);

      if (!alignedAlloc)
        continue;
      size_t rounded = (size + align - 1) & ~(align - 1);
      p = aligned_alloc(align, rounded);
      CHECK(p && (uintptr_t)p % align == 0);
      memset(p, 2, rounded);
      held.push_back(p);
    }
    for (void *q : held)
      free(q);
  }
}

struct alignas(128) Overaligned {
  char data[300];
};

static void checkOperators() {
  for (int i = 0; i < 2000; i++) {
    int *one = opaque(new int(i));
    char *many = opaque(new char[i + 1]);
    Overaligned *aligned = opaque(new Overaligned);
    Overaligned *alignedMany = opaque(new Overaligned[3]);
    CHECK((uintptr_t)aligned % 128 == 0 && (uintptr_t)alignedMany % 128 == 0);
    memset(many, i, i + 1);
    CHECK(*one == i);
    delete one;
    delete[] many;
    delete aligned;
    delete[] alignedMany;
  }
}

struct Object {
  unsigned char *p = nullptr;
  size_t size = 0;
  unsigned char tag = 0;
  void fill(unsigned char t) {
    tag = t;
    memset(p, t, size);
  }
  void check() const {
    for (size_t i = 0; i < size; i += (size > 256 ? 61 : 1))
      CHECK(p[i] == tag);
    if (size)
      CHECK(p[size - 1] == tag);
  }
};

static std::mutex exchangeLock;
static std::vector<Object> exchange;

// Random operations, passing some objects to other threads to be freed.
static void churn(unsigned seed, int operations) {
  std::vector<Object> live(500);
  for (int i = 0; i < operations; i++) {
    Object &o = live[rand_r(&seed) % live.size()];
    unsigned char tag = (unsigned char)rand_r(&seed);
    size_t size = 1 + rand_r(&seed) % (rand_r(&seed) % 200 ? 2000 : 300000);
    o.check();
    if (o.p && rand_r(&seed) % 4 == 0) {
      size_t common = o.size < size ? o.size : size;
      o.p = (unsigned char *)realloc(o.p, size);
      CHECK(o.p);
      o.size = common;
      o.check();
    } else {
      if (o.p && rand_r(&seed) % 4 == 0) {
        std::lock_guard<std::mutex> guard(exchangeLock);
        exchange.push_back(o);
        if (exchange.size() > 200) {
          size_t j = rand_r(&seed) % exchange.size();
          std::swap(exchange[j], exchange.back());
          exchange.back().check();
          free(exchange.back().p);
          exchange.pop_back();
        }
      } else {
        free(o.p);
      }
      o.p = (unsigned char *)malloc(size);
      CHECK(o.p);
    }
    o.size = size;
    o.fill(tag);
  }
  for (Object &o : live) {
    o.check();
    free(o.p);
  }
}

static void checkThreads() {
  // Long-lived threads, then many short-lived ones.
  Threads threads;
  for (unsigned i = 0; i < 8; i++)
    threads.start([i] { churn(i + 1, 100000); });
  threads.join();
  for (unsigned round = 0; round < 50; round++) {
    for (unsigned i = 0; i < 8; i++)
      threads.start([=] { churn(round * 8 + i, 500); });
    threads.join();
  }
  for (Object &o : exchange) {
    o.check();
    free(o.p);
  }
  exchange.clear();
}

static void checkFork() {
  std::atomic<bool> stop{false};
  Threads threads;
  for (int i = 0; i < 3; i++)
    threads.start([&stop] {
      while (!stop)
        free(opaque(malloc(100)));
    });
  for (int i = 0; i < 30; i++) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
      alarm(20); // a deadlock in the child becomes a failure
      for (int j = 1; j < 1000; j++) {
        void *p = opaque(malloc(j));
        CHECK(p);
        free(p);
      }
      _exit(0);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
  }
  stop = true;
  threads.join();
}

int main(int argc, char **argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  size_t maxAlign = 65536;
  bool alignedAlloc = true;
  bool forks = true;
  bool huge = true;
  for (int i = 2; i < argc; i++) {
    if (!strncmp(argv[i], "--max-align=", 12))
      maxAlign = strtoul(argv[i] + 12, nullptr, 10);
    else if (!strcmp(argv[i], "--no-aligned-alloc"))
      alignedAlloc = false;
    else if (!strcmp(argv[i], "--no-fork"))
      forks = false;
    else if (!strcmp(argv[i], "--no-huge"))
      huge = false;
    else
      CHECK(!"unknown option");
  }
  if (argc > 1) {
    checkInterposed(argv[1], alignedAlloc);
    puts("interposed: ok");
  }
  checkBasics(huge);
  puts("basics: ok");
  checkAlignment(maxAlign, alignedAlloc);
  puts("alignment: ok");
  checkOperators();
  puts("operators: ok");
  checkThreads();
  puts("threads: ok");
  if (forks) {
    checkFork();
    puts("fork: ok");
  }
}

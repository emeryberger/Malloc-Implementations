// Uses alloc8 (https://github.com/emeryberger/alloc8) to replace the system
// allocator with TLSF.

#include <alloc8/alloc8.h>

extern "C" {
#include "tlsf.h"

  size_t tlsf_get_object_size (void *);
  void   tlsf_lock (void);
  void   tlsf_unlock (void);
}

class TLSFHeap {
public:

  // alloc8 constructs the heap exactly once, so creating the default pool here
  // keeps threads from racing to create it.
  TLSFHeap() { tlsf_free (tlsf_malloc (1)); }

  void * malloc (size_t sz) { return tlsf_malloc (sz); }
  void free (void * ptr) { tlsf_free (ptr); }
  void * realloc (void * ptr, size_t sz) { return tlsf_realloc (ptr, sz); }
  void * memalign (size_t align, size_t sz) { return tlsf_memalign (align, sz); }
  size_t getSize (void * ptr) { return tlsf_get_object_size (ptr); }
  void lock() { tlsf_lock(); }
  void unlock() { tlsf_unlock(); }
};

using TLSFRedirect = alloc8::HeapRedirect<TLSFHeap>;
ALLOC8_REDIRECT(TLSFRedirect);

// The test program's shared counters, and the allocation watch: operator new and delete replaced for the
// whole program, counting while `inAudio` is set.
#include "TestHelpers.h"

// Allocation watch: every heap allocation or free made while `inAudio` is set on this thread is
// counted. The audio thread must make none (an allocation can block on a lock and cause a dropout).
std::atomic<long> audioAllocs { 0 }, renderAllocs { 0 };
thread_local bool inAudio = false;
void* operator new (std::size_t n)                  { if (inAudio) ++audioAllocs; if (void* p = std::malloc (n ? n : 1)) return p; throw std::bad_alloc(); }
void* operator new[] (std::size_t n)                { return operator new (n); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept   { if (inAudio) ++audioAllocs; return std::malloc (n ? n : 1); }
void* operator new[] (std::size_t n, const std::nothrow_t&) noexcept { if (inAudio) ++audioAllocs; return std::malloc (n ? n : 1); }
void operator delete (void* p) noexcept             { if (p != nullptr && inAudio) ++audioAllocs; std::free (p); }
void operator delete[] (void* p) noexcept           { operator delete (p); }
void operator delete (void* p, std::size_t) noexcept   { operator delete (p); }
void operator delete[] (void* p, std::size_t) noexcept { operator delete (p); }


int passed = 0, failed = 0;

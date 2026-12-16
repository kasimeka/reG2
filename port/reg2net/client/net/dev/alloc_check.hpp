// port/net dev: the client's heap allocations in its steady state, counted in a build with REG2CLIENT_ALLOC_CHECK
// (cmake -DREG2CLIENT_ALLOC_CHECK=ON, macOS: libmalloc's malloc_logger hook). Each call site
// allocating inside a Scope is logged once ("net: ALLOC"), with its backtrace; the counts go with the client's
// periodic log lines. Elsewhere the scope is empty and nothing is counted.
#pragma once
#include <stdint.h>

namespace net
{
namespace alloc
{
#ifdef REG2CLIENT_ALLOC_CHECK
// While one lives with <steady>, the calling thread's allocations count (nestable: the outermost decides)
class Scope
{
  public:
    Scope(const char* where, bool steady);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
// While one lives, nothing counts (nestable): the test bot's brain (--bot), a dev tool beside the client
class Exempt
{
  public:
    Exempt();
    ~Exempt();
    Exempt(const Exempt&) = delete;
    Exempt& operator=(const Exempt&) = delete;
};
uint64_t Count(); // every steady allocation so far
#else
class Scope
{
  public:
    Scope(const char*, bool)
    {
    }
};
class Exempt
{
};
inline uint64_t Count()
{
    return 0;
}
#endif
} // namespace alloc
} // namespace net

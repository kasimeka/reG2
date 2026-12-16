// alloc_check.hpp: every allocation the system allocator makes (C and C++ alike, the game's own crt::malloc too) seen
// through libmalloc's malloc_logger, the hook its stack logging uses. The hook runs inside the allocator, so it only
// notes the call stack; a scope's end reports the new sites, outside it
#ifdef REG2CLIENT_ALLOC_CHECK
#include "alloc_check.hpp"
#ifndef __APPLE__
#error "REG2CLIENT_ALLOC_CHECK counts through macOS's malloc_logger"
#endif
#include <algorithm>
#include <atomic>
#include <cxxabi.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

typedef void(MallocLogger)(uint32_t type, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3, uintptr_t result, uint32_t skip);
extern "C" MallocLogger* malloc_logger;

namespace
{
const uint32_t kLogAllocate = 2; // libmalloc's MALLOC_LOG_TYPE_ALLOCATE
const uint32_t kLogDeallocate = 4; // with ALLOCATE: a realloc
const int kFrames = 14; // of a site's backtrace
const int kSkip = 3; // the hook's own frames and the allocator's
const int kPending = 64; // sites noted in one scope; more are counted only
const int kSites = 1024; // sites reported; more are counted only

struct Site
{
    void* pcs[kFrames];
    int n;
    size_t size;
    uintptr_t key; // the backtrace's, below the allocator
};

// The scopes' thread's alone (the game thread): no thread_local, whose first use on a thread allocates, in the hook
std::atomic<pthread_t> gThread{nullptr};
const char* gWhere = nullptr; // the outermost scope's, while it is steady
int gDepth = 0;
Site gPending[kPending];
int gPendingCount = 0;
std::atomic<uint64_t> gCount{0};
uintptr_t gSites[kSites];
int gSiteCount = 0;
MallocLogger* gChained = nullptr;
int gExempt = 0;

uintptr_t SiteKey(const Site& s)
{
    uintptr_t h = 1469598103934665603ull;
    for (int i = kSkip; i < s.n; i++)
    {
        h = (h ^ (uintptr_t)s.pcs[i]) * 1099511628211ull;
    }
    return h;
}

bool Known(uintptr_t key)
{
    return std::find(gSites, gSites + gSiteCount, key) != gSites + gSiteCount;
}

void OnMalloc(uint32_t type, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3, uintptr_t result, uint32_t skip)
{
    if (gChained)
    {
        gChained(type, arg1, arg2, arg3, result, skip + 1);
    }
    if (!(type & kLogAllocate) || pthread_self() != gThread.load(std::memory_order_relaxed) || !gWhere || gExempt)
    {
        return;
    }
    gCount++;
    Site s;
    s.n = backtrace(s.pcs, kFrames);
    s.size = (size_t)(type & kLogDeallocate ? arg3 : arg2); // a realloc's new size comes third
    s.key = SiteKey(s);
    if (gPendingCount < kPending && !Known(s.key) &&
        std::none_of(gPending, gPending + gPendingCount, [&](const Site& p) { return p.key == s.key; }))
    {
        gPending[gPendingCount++] = s;
    }
}

void Report(const char* where)
{
    const int count = gPendingCount;
    gPendingCount = 0;
    for (int k = 0; k < count && gSiteCount < kSites; k++)
    {
        const Site s = gPending[k];
        gSites[gSiteCount++] = s.key;
        printf("net: ALLOC %zu bytes in %s:", s.size, where);
        for (int i = kSkip; i < s.n; i++)
        {
            Dl_info info;
            const char* name = dladdr(s.pcs[i], &info) && info.dli_sname ? info.dli_sname : "?";
            int status = 0;
            char* readable = abi::__cxa_demangle(name, nullptr, nullptr, &status);
            printf(" < %s", status == 0 && readable ? readable : name);
            free(readable);
        }
        printf("\n");
    }
}
} // namespace

net::alloc::Scope::Scope(const char* where, bool steady)
{
    if (malloc_logger != OnMalloc)
    {
        gThread = pthread_self();
        gChained = malloc_logger;
        malloc_logger = OnMalloc;
    }
    if (pthread_self() != gThread.load())
    {
        printf("net: ALLOC scopes on two threads: only the first is counted\n");
        abort();
    }
    if (gDepth++ == 0)
    {
        gWhere = steady ? where : nullptr;
    }
}

net::alloc::Scope::~Scope()
{
    if (--gDepth == 0)
    {
        const char* where = gWhere;
        gWhere = nullptr; // the report's own allocations aren't the client's
        if (where)
        {
            Report(where);
        }
    }
}

net::alloc::Exempt::Exempt()
{
    gExempt++;
}

net::alloc::Exempt::~Exempt()
{
    gExempt--;
}

uint64_t net::alloc::Count()
{
    return gCount;
}
#endif

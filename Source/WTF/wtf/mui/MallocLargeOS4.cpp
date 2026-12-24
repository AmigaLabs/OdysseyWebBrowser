// Large-block allocator for AmigaOS 4 (see docs/MEMORY.md, H1).
//
// clib4 malloc only returns memory to the system when a whole region is empty, so big temporary
// buffers placed between long-lived small blocks stay pinned and the process grows without bound.
// Blocks >= LargeThreshold are served straight from exec AllocVec so FreeVec gives them back at once.
// Everything else still goes to clib4 malloc; on ARiAOS4 ARM blocks up to 8 KB have arenas of their own (below).
//
// Hooked in with the linker (--wrap=malloc,calloc,realloc,free,memalign,malloc_usable_size on the Odyssey
// target), so every caller in the executable (WTF, cairo, freetype, curl, sqlite...) is covered and any
// pointer can be passed to free()/realloc(). To switch this off, remove the --wrap options.
//
// A large block is laid out as: [padding][16-byte header][user data], the header being
// {magic, magic ^ user-pointer, AllocVec base, user size}. free() recognises large blocks by that header.
// Aligned slabs: memalign() with an alignment of 4 to 32 KB and a size no larger than it (JavaScriptCore's
// 16 KB MarkedBlocks, at 16 KB alignment) is served from slabs of 512 KB taken with AllocVec, one slot per
// request, slots back to back. clib4 needs a chunk header right below the data, so each such block cost it
// ~32 KB; here it costs its own size plus ~3% for the slab's alignment slack, and an empty slab goes back to
// the system. The slots carry no header: a slab is found from the pointer in a sorted table, which free()
// only consults for pointers aligned to 4 KB.
//
// shortcut: reads 16 bytes before every freed pointer, fine for clib4 blocks (they have a header), upgrade if a
// foreign allocator's pointers are ever freed here.

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <atomic>

#include <proto/exec.h>
#include <exec/semaphores.h>

extern "C" {
void* __real_malloc(size_t);
void* __real_calloc(size_t, size_t);
void* __real_realloc(void*, size_t);
void* __real_memalign(size_t, size_t);
void __real_free(void*);
size_t __real_malloc_usable_size(void*);
void* __wrap_malloc(size_t);
void __wrap_free(void*);
}

// Live-byte statistics for the memory probe (docs/MEMORY.md). Only compiled in with -DOWB_MEMORY_DEBUG=ON: they cost a
// malloc_usable_size() call and atomic updates on every allocation.
#if defined(OWB_MEMORY_DEBUG) && OWB_MEMORY_DEBUG
#define OWB_MEM_STATS 1
#else
#define OWB_MEM_STATS 0
#endif

namespace {

constexpr size_t LargeThreshold = 64 * 1024;
constexpr uint32_t Magic = 0x4F574C42; // "OWLB"
constexpr uint32_t PointerMask = 0xA5C3A5C3;

struct Header {
    uint32_t magic;
    uint32_t check;
    void* base;
    size_t size;
};
static_assert(sizeof(Header) == 16, "header must be 16 bytes");

#if OWB_MEM_STATS
// Buckets: <=128, <=1K, <=4K, <=16K, <=64K, <=1M, >1M.
std::atomic<size_t> s_live { 0 };
std::atomic<size_t> s_buckets[7];
std::atomic<size_t> s_largeLive { 0 };
std::atomic<size_t> s_largeCount { 0 };

inline unsigned bucketFor(size_t n) { return n <= 128 ? 0 : n <= 1024 ? 1 : n <= 4096 ? 2 : n <= 16384 ? 3 : n <= 65536 ? 4 : n <= 1048576 ? 5 : 6; }
inline void track(size_t n) { s_live.fetch_add(n, std::memory_order_relaxed); s_buckets[bucketFor(n)].fetch_add(n, std::memory_order_relaxed); }
inline void untrack(size_t n) { s_live.fetch_sub(n, std::memory_order_relaxed); s_buckets[bucketFor(n)].fetch_sub(n, std::memory_order_relaxed); }
inline size_t statSize(void* p) { return __real_malloc_usable_size(p); }
#else
inline void track(size_t) { }
inline void untrack(size_t) { }
inline size_t statSize(void*) { return 0; }
#endif

// Every large block is on this list, its links at the start of what AllocVec returned: the system does not take
// back what a program that ends still holds, so the last destructor does (giveBackAll).
struct LargeLink {
    LargeLink* prev;
    LargeLink* next;
    uint32_t pad[2];
};
static_assert(sizeof(LargeLink) == 16, "links must be 16 bytes");
LargeLink* s_large;
std::atomic<bool> s_givenBack { false }; // giveBackAll has run: what it freed must not be freed again

void slabLock();
void slabUnlock();

inline Header* largeHeader(void* p)
{
    auto* h = reinterpret_cast<Header*>(static_cast<char*>(p) - sizeof(Header));
    return (h->magic == Magic && h->check == (Magic ^ PointerMask ^ reinterpret_cast<uintptr_t>(p))) ? h : nullptr;
}

void* largeAlloc(size_t size, size_t alignment, bool clear)
{
    if (alignment < 16)
        alignment = 16;
    size_t total = size + alignment + sizeof(Header) + sizeof(LargeLink);
    if (total < size)
        return nullptr;
    char* base = static_cast<char*>(AllocVec(total, MEMF_SHARED | (clear ? MEMF_CLEAR : 0)));
    if (!base)
        return nullptr;
    uintptr_t p = (reinterpret_cast<uintptr_t>(base) + sizeof(LargeLink) + sizeof(Header) + alignment - 1) & ~(uintptr_t)(alignment - 1);
    auto* h = reinterpret_cast<Header*>(p - sizeof(Header));
    h->magic = Magic;
    h->check = Magic ^ PointerMask ^ static_cast<uint32_t>(p);
    h->base = base;
    h->size = size;
    auto* link = reinterpret_cast<LargeLink*>(base);
    link->prev = nullptr;
    slabLock();
    link->next = s_large;
    if (s_large)
        s_large->prev = link;
    s_large = link;
    slabUnlock();
    track(size);
#if OWB_MEM_STATS
    s_largeLive.fetch_add(size, std::memory_order_relaxed);
    s_largeCount.fetch_add(1, std::memory_order_relaxed);
#endif
    return reinterpret_cast<void*>(p);
}

void largeFree(Header* h)
{
    untrack(h->size);
#if OWB_MEM_STATS
    s_largeLive.fetch_sub(h->size, std::memory_order_relaxed);
    s_largeCount.fetch_sub(1, std::memory_order_relaxed);
#endif
    void* base = h->base;
    auto* link = static_cast<LargeLink*>(base);
    slabLock();
    if (link->prev)
        link->prev->next = link->next;
    else
        s_large = link->next;
    if (link->next)
        link->next->prev = link->prev;
    slabUnlock();
    h->magic = 0; // a stale pointer can no longer be mistaken for a live large block
    FreeVec(base);
}

inline void* smallTrack(void* p)
{
    if (p)
        track(statSize(p));
    return p;
}


// ---- aligned slabs ----

constexpr size_t SlabMinAlign = 4 * 1024;
constexpr size_t SlabMaxAlign = 32 * 1024;
constexpr unsigned SlabClasses = 4; // 4, 8, 16, 32 KB
constexpr size_t SlabBytes = 512 * 1024;
constexpr unsigned SlabMaxSlots = SlabBytes / SlabMinAlign; // 128

struct Slab {
    char* base;            // what AllocVec returned
    uintptr_t start;       // first slot, aligned to 'align'
    uint32_t align;
    uint16_t slots;
    uint16_t used;
    uint32_t freeMap[SlabMaxSlots / 32]; // bit set = slot free
    Slab* prev;            // on its class's list of slabs with a free slot
    Slab* next;
    bool listed;
};

struct SlabState {
    SignalSemaphore lock;
    Slab* avail[SlabClasses];  // slabs with at least one free slot
    Slab* spare[SlabClasses];  // one empty slab kept per class, listed in avail
    Slab** table;              // every slab, sorted by start
    unsigned count;
    unsigned capacity;
};

SlabState s_slab;
std::atomic<int> s_slabReady { 0 }; // 0 not set up, 1 being set up, 2 ready
std::atomic<uintptr_t> s_slabLow { UINTPTR_MAX };
std::atomic<uintptr_t> s_slabHigh { 0 };

void slabLock()
{
    if (s_slabReady.load(std::memory_order_acquire) != 2) {
        int expected = 0;
        if (s_slabReady.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
            memset(&s_slab, 0, sizeof(s_slab));
            InitSemaphore(&s_slab.lock);
            s_slabReady.store(2, std::memory_order_release);
        } else {
            while (s_slabReady.load(std::memory_order_acquire) != 2)
                ; // set up by another task in a few instructions
        }
    }
    ObtainSemaphore(&s_slab.lock);
}

void slabUnlock() { ReleaseSemaphore(&s_slab.lock); }

inline int slabClass(size_t alignment, size_t n)
{
    if (alignment < SlabMinAlign || alignment > SlabMaxAlign || (alignment & (alignment - 1)) || n > alignment || !n)
        return -1;
    int c = 0;
    for (size_t a = SlabMinAlign; a < alignment; a <<= 1)
        c++;
    return c;
}

void slabListAdd(int c, Slab* s)
{
    s->prev = nullptr;
    s->next = s_slab.avail[c];
    if (s->next)
        s->next->prev = s;
    s_slab.avail[c] = s;
    s->listed = true;
}

void slabListRemove(int c, Slab* s)
{
    if (s->prev)
        s->prev->next = s->next;
    else
        s_slab.avail[c] = s->next;
    if (s->next)
        s->next->prev = s->prev;
    s->prev = s->next = nullptr;
    s->listed = false;
}

// Index of the first slab whose start is above 'p'.
unsigned slabUpper(uintptr_t p)
{
    unsigned lo = 0, hi = s_slab.count;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (s_slab.table[mid]->start <= p)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

Slab* slabFind(uintptr_t p)
{
    unsigned i = slabUpper(p);
    if (!i)
        return nullptr;
    Slab* s = s_slab.table[i - 1];
    return p < s->start + (uintptr_t)s->slots * s->align ? s : nullptr;
}

Slab* slabCreate(int c)
{
    size_t align = SlabMinAlign << c;
    if (s_slab.count == s_slab.capacity) {
        unsigned cap = s_slab.capacity ? s_slab.capacity * 2 : 64;
        auto** t = static_cast<Slab**>(__real_realloc(s_slab.table, cap * sizeof(Slab*)));
        if (!t)
            return nullptr;
        s_slab.table = t;
        s_slab.capacity = cap;
    }
    auto* s = static_cast<Slab*>(__real_malloc(sizeof(Slab)));
    if (!s)
        return nullptr;
    char* base = static_cast<char*>(AllocVec(SlabBytes + align, MEMF_SHARED));
    if (!base) {
        __real_free(s);
        return nullptr;
    }
    memset(s, 0, sizeof(*s));
    s->base = base;
    s->start = (reinterpret_cast<uintptr_t>(base) + align - 1) & ~(uintptr_t)(align - 1);
    s->align = align;
    s->slots = SlabBytes / align;
    for (unsigned i = 0; i < s->slots; i++)
        s->freeMap[i / 32] |= 1u << (i % 32);

    unsigned at = slabUpper(s->start);
    memmove(s_slab.table + at + 1, s_slab.table + at, (s_slab.count - at) * sizeof(Slab*));
    s_slab.table[at] = s;
    s_slab.count++;

    uintptr_t low = s_slabLow.load(std::memory_order_relaxed);
    if (s->start < low)
        s_slabLow.store(s->start, std::memory_order_relaxed);
    uintptr_t end = s->start + SlabBytes;
    if (end > s_slabHigh.load(std::memory_order_relaxed))
        s_slabHigh.store(end, std::memory_order_relaxed);

    slabListAdd(c, s);
    return s;
}

void slabDestroy(int c, Slab* s)
{
    if (s->listed)
        slabListRemove(c, s);
    unsigned at = slabUpper(s->start) - 1; // the table holds s itself
    memmove(s_slab.table + at, s_slab.table + at + 1, (s_slab.count - at - 1) * sizeof(Slab*));
    s_slab.count--;
    FreeVec(s->base);
    __real_free(s);
}

void* slabAlloc(int c)
{
    slabLock();
    Slab* s = s_slab.avail[c];
    if (!s && !(s = slabCreate(c))) {
        slabUnlock();
        return nullptr;
    }
    if (s == s_slab.spare[c])
        s_slab.spare[c] = nullptr;
    unsigned slot = 0;
    for (unsigned w = 0; w < SlabMaxSlots / 32; w++) {
        if (s->freeMap[w]) {
            slot = w * 32 + __builtin_ctz(s->freeMap[w]);
            s->freeMap[w] &= ~(1u << (slot % 32));
            break;
        }
    }
    if (++s->used == s->slots)
        slabListRemove(c, s);
    slabUnlock();
    track(s->align);
    return reinterpret_cast<void*>(s->start + (uintptr_t)slot * s->align);
}

// A pointer that may be a slot: aligned to 4 KB and inside the span the slabs have covered.
inline bool slabCandidate(void* p)
{
    uintptr_t a = reinterpret_cast<uintptr_t>(p);
    return !(a & (SlabMinAlign - 1)) && a >= s_slabLow.load(std::memory_order_relaxed)
        && a < s_slabHigh.load(std::memory_order_relaxed);
}

// Frees 'p' if it is a slot; false if it is not one.
bool slabFree(void* p)
{
    if (!slabCandidate(p))
        return false;
    uintptr_t a = reinterpret_cast<uintptr_t>(p);
    slabLock();
    Slab* s = slabFind(a);
    if (!s) {
        slabUnlock();
        return false;
    }
    int c = slabClass(s->align, s->align);
    unsigned slot = (a - s->start) / s->align;
    untrack(s->align);
    s->freeMap[slot / 32] |= 1u << (slot % 32);
    s->used--;
    if (!s->listed)
        slabListAdd(c, s);
    if (!s->used) {
        // Keep one empty slab per class against a free/alloc see-saw; give the rest back.
        if (!s_slab.spare[c])
            s_slab.spare[c] = s;
        else if (s_slab.spare[c] != s)
            slabDestroy(c, s);
    }
    slabUnlock();
    return true;
}

// The slot size if 'p' is a slot, else 0.
size_t slabSize(void* p)
{
    if (!slabCandidate(p))
        return 0;
    slabLock();
    Slab* s = slabFind(reinterpret_cast<uintptr_t>(p));
    size_t n = s ? s->align : 0;
    slabUnlock();
    return n;
}

// ---- small blocks ----
//
// clib4 has one heap and one kernel mutex for the whole program, which every malloc() and free() takes: 18% of the
// time of a script-heavy page went there on the Pi 400, and a compiler thread only added waiting. Up to SmallMax bytes
// the blocks come from here instead: a few arenas, each with a free list per size. A thread starts at the arena its
// stack points to and goes on to the next when that one is taken, so nobody ever waits. An arena that collects too
// many free blocks (one thread allocates, another frees) hands them to the shared lists in batches.
// The class of a block is that of its 64 KB page, so blocks carry no header.

#if defined(__ARIAOS4__) && defined(__arm__)
#define OWB_SMALL_ARENAS 1
#else
#define OWB_SMALL_ARENAS 0
#endif

#if OWB_SMALL_ARENAS

constexpr size_t SmallMax = 8 * 1024;
constexpr unsigned SmallClasses = 48; // 32 steps of 16 bytes to 512, then 4 per doubling
constexpr unsigned SmallArenas = 8;
constexpr unsigned SmallPageShift = 16;
constexpr size_t SmallPage = 1u << SmallPageShift;
constexpr size_t SmallChunk = 2 * 1024 * 1024;

struct FreeBlock {
    FreeBlock* next;
    FreeBlock* nextBatch; // only in the first block of a batch on a shared list
};

struct SmallLock {
    std::atomic<uint32_t> taken { 0 };
    bool tryLock() { return !taken.load(std::memory_order_relaxed) && !taken.exchange(1, std::memory_order_acquire); }
    void unlock() { taken.store(0, std::memory_order_release); }
};

struct alignas(64) SmallArena {
    SmallLock lock;
    struct { FreeBlock* free; uint32_t count; } bin[SmallClasses];
};

struct alignas(64) SmallShared {
    SmallLock lock;
    FreeBlock* batches; // each of smallBatch() blocks
    char* bump;         // what is left of the class's newest page
    char* bumpEnd;
};

struct SmallChunkHeader { SmallChunkHeader* next; };

SmallArena s_arena[SmallArenas];
SmallShared s_shared[SmallClasses];
SmallLock s_chunkLock;
SmallChunkHeader* s_chunks;
char* s_pages;
char* s_pagesEnd;
uint8_t s_pageClass[1u << (32 - SmallPageShift)]; // class + 1, 0 = not ours

inline unsigned smallClass(size_t n) // n <= SmallMax
{
    if (n <= 512)
        return n ? (n - 1) >> 4 : 0;
    unsigned top = 31 - __builtin_clz(static_cast<uint32_t>(n - 1)); // 9..12
    return 32 + (top - 9) * 4 + (((n - 1) >> (top - 2)) & 3);
}

inline size_t smallClassSize(unsigned c)
{
    if (c < 32)
        return (c + 1) << 4;
    c -= 32;
    return static_cast<size_t>(5 + (c & 3)) << (7 + (c >> 2));
}

inline unsigned smallBatch(unsigned c)
{
    unsigned n = 8192 / smallClassSize(c);
    return n > 64 ? 64 : n < 4 ? 4 : n;
}

inline int smallPageClass(void* p) { return static_cast<int>(s_pageClass[reinterpret_cast<uintptr_t>(p) >> SmallPageShift]) - 1; }

inline unsigned smallHome()
{
    uintptr_t sp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    return ((sp >> 20) * 0x9E3779B1u) >> 29;
}

// A fresh page for class 'c'; its shared lock is held.
bool smallNewPage(unsigned c)
{
    if (!s_chunkLock.tryLock())
        return false;
    if (s_pages == s_pagesEnd) {
        char* base = static_cast<char*>(AllocVec(SmallChunk + SmallPage, MEMF_SHARED));
        if (!base) {
            s_chunkLock.unlock();
            return false;
        }
        auto* chunk = reinterpret_cast<SmallChunkHeader*>(base);
        chunk->next = s_chunks;
        s_chunks = chunk;
        s_pages = reinterpret_cast<char*>((reinterpret_cast<uintptr_t>(base) + sizeof(SmallChunkHeader) + SmallPage - 1) & ~(SmallPage - 1));
        s_pagesEnd = s_pages + SmallChunk - SmallPage; // the header may have cost the last page
    }
    char* page = s_pages;
    s_pages += SmallPage;
    s_chunkLock.unlock();
    s_pageClass[reinterpret_cast<uintptr_t>(page) >> SmallPageShift] = c + 1;
    size_t size = smallClassSize(c);
    s_shared[c].bump = page;
    s_shared[c].bumpEnd = page + SmallPage / size * size;
    return true;
}

// Fills the empty bin 'c' of a locked arena.
bool smallRefill(SmallArena& a, unsigned c)
{
    SmallShared& shared = s_shared[c];
    if (!shared.lock.tryLock())
        return false;
    unsigned want = smallBatch(c);
    if (FreeBlock* batch = shared.batches) {
        shared.batches = batch->nextBatch;
        shared.lock.unlock();
        a.bin[c].free = batch;
        a.bin[c].count = want;
        return true;
    }
    if (shared.bump == shared.bumpEnd && !smallNewPage(c)) {
        shared.lock.unlock();
        return false;
    }
    size_t size = smallClassSize(c);
    unsigned left = (shared.bumpEnd - shared.bump) / size;
    unsigned n = left < want ? left : want;
    char* p = shared.bump;
    shared.bump += n * size;
    shared.lock.unlock();
    a.bin[c].free = reinterpret_cast<FreeBlock*>(p);
    a.bin[c].count = n;
    for (unsigned i = 1; i < n; i++, p += size)
        reinterpret_cast<FreeBlock*>(p)->next = reinterpret_cast<FreeBlock*>(p + size);
    reinterpret_cast<FreeBlock*>(p)->next = nullptr;
    return true;
}

// nullptr when clib4 has to serve the request: no memory for a page, or every arena taken this instant.
void* smallAlloc(size_t n)
{
    unsigned c = smallClass(n);
    unsigned home = smallHome();
    for (unsigned i = 0; i < SmallArenas; i++) {
        SmallArena& a = s_arena[(home + i) % SmallArenas];
        if (!a.lock.tryLock())
            continue;
        auto& bin = a.bin[c];
        if (!bin.free && !smallRefill(a, c)) {
            a.lock.unlock();
            continue;
        }
        FreeBlock* b = bin.free;
        bin.free = b->next;
        bin.count--;
        a.lock.unlock();
        return b;
    }
    return nullptr;
}

void smallFree(void* p, unsigned c)
{
    auto* b = static_cast<FreeBlock*>(p);
    unsigned home = smallHome();
    for (unsigned i = 0;; i++) { // some arena is free within a few instructions: holders never wait
        SmallArena& a = s_arena[(home + i) % SmallArenas];
        if (!a.lock.tryLock()) {
            if (i % (SmallArenas * 16) == SmallArenas * 16 - 1)
                Reschedule(); // all their holders were preempted
            continue;
        }
        auto& bin = a.bin[c];
        b->next = bin.free;
        bin.free = b;
        unsigned batch = smallBatch(c);
        if (++bin.count >= 4 * batch && s_shared[c].lock.tryLock()) {
            FreeBlock* first = bin.free;
            FreeBlock* last = first;
            for (unsigned k = 1; k < batch; k++)
                last = last->next;
            bin.free = last->next;
            bin.count -= batch;
            last->next = nullptr;
            first->nextBatch = s_shared[c].batches;
            s_shared[c].batches = first;
            s_shared[c].lock.unlock();
        }
        a.lock.unlock();
        return;
    }
}

#endif // OWB_SMALL_ARENAS

// The program's end: after every other destructor (the lowest priority a program may use), and so after the threads
// were joined. What is still allocated goes back to the system.
__attribute__((destructor(101), used)) void giveBackAll()
{
    slabLock(); // sets the lock up when nothing large was ever asked for
    s_givenBack.store(true, std::memory_order_release);
    while (LargeLink* link = s_large) {
        s_large = link->next;
        FreeVec(link);
    }
    for (unsigned i = 0; i < s_slab.count; i++)
        FreeVec(s_slab.table[i]->base);
    s_slab.count = 0;
    memset(s_slab.avail, 0, sizeof(s_slab.avail));
    memset(s_slab.spare, 0, sizeof(s_slab.spare));
#if OWB_SMALL_ARENAS
    while (SmallChunkHeader* chunk = s_chunks) {
        s_chunks = chunk->next;
        FreeVec(chunk);
    }
#endif
    slabUnlock();
}

} // namespace

#if OWB_MEM_STATS
namespace WTF {
// Used by the memory probe (WebKitLegacy/mui/MemoryProbeMUI.cpp).
size_t fastMallocLiveBytes() { return s_live.load(std::memory_order_relaxed); }
size_t fastMallocLiveBucket(unsigned i) { return s_buckets[i].load(std::memory_order_relaxed); }
size_t fastMallocLargeBytes() { return s_largeLive.load(std::memory_order_relaxed); }
size_t fastMallocLargeCount() { return s_largeCount.load(std::memory_order_relaxed); }
}
#endif

extern "C" {

void* __wrap_malloc(size_t n)
{
    if (n >= LargeThreshold)
        return largeAlloc(n, 16, false);
#if OWB_SMALL_ARENAS
    if (n <= SmallMax && !s_givenBack.load(std::memory_order_relaxed)) {
        if (void* p = smallAlloc(n))
            return p;
    }
#endif
    return smallTrack(__real_malloc(n));
}

void* __wrap_calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size)
        return nullptr;
    size_t n = count * size;
    if (n >= LargeThreshold)
        return largeAlloc(n, 16, true);
#if OWB_SMALL_ARENAS
    if (n <= SmallMax) {
        void* p = __wrap_malloc(n);
        if (p)
            memset(p, 0, n);
        return p;
    }
#endif
    return smallTrack(__real_calloc(count, size));
}

void* __wrap_memalign(size_t alignment, size_t n)
{
    int c = slabClass(alignment, n);
    if (c >= 0)
        return slabAlloc(c);
    if (n >= LargeThreshold)
        return largeAlloc(n, alignment, false);
#if OWB_SMALL_ARENAS
    if (alignment <= 16)
        return __wrap_malloc(n);
#endif
    return smallTrack(__real_memalign(alignment, n));
}

void __wrap_free(void* p)
{
    if (!p)
        return;
    // The program is ending and its large memory is gone: nothing says any more what 'p' was (its header may be
    // another program's memory by now), and the C library takes back its own heap by itself.
    if (s_givenBack.load(std::memory_order_acquire))
        return;
#if OWB_SMALL_ARENAS
    if (int c = smallPageClass(p); c >= 0) {
        smallFree(p, c);
        return;
    }
#endif
    if (slabFree(p))
        return;
    if (auto* h = largeHeader(p)) {
        largeFree(h);
        return;
    }
    untrack(statSize(p));
    __real_free(p);
}

size_t __wrap_malloc_usable_size(void* p)
{
    if (!p)
        return 0;
#if OWB_SMALL_ARENAS
    if (int c = smallPageClass(p); c >= 0)
        return smallClassSize(c);
#endif
    if (size_t n = slabSize(p))
        return n;
    if (auto* h = largeHeader(p))
        return h->size;
    return __real_malloc_usable_size(p);
}

void* __wrap_realloc(void* p, size_t n)
{
    if (!p)
        return __wrap_malloc(n);
    if (!n) {
        __wrap_free(p);
        return nullptr;
    }

#if OWB_SMALL_ARENAS
    if (int c = smallPageClass(p); c >= 0) {
        size_t have = smallClassSize(c);
        if (n <= have && (n > have / 2 || have <= 64))
            return p;
        void* q = __wrap_malloc(n);
        if (!q)
            return nullptr;
        memcpy(q, p, n < have ? n : have);
        __wrap_free(p);
        return q;
    }
#endif
    if (size_t slot = slabSize(p)) {
        if (n <= slot)
            return p;
        void* q = __wrap_malloc(n);
        if (!q)
            return nullptr;
        memcpy(q, p, slot);
        __wrap_free(p);
        return q;
    }

    auto* h = largeHeader(p);
    if (h || n >= LargeThreshold) {
        size_t oldSize = h ? h->size : __real_malloc_usable_size(p);

        if (h && n >= LargeThreshold && n <= oldSize && n >= oldSize / 2)
            return p; // shrink a little in place

        // Moving between the two allocators (or growing a large block): copy, then free the old block.
        void* q = __wrap_malloc(n);
        if (!q)
            return nullptr;
        memcpy(q, p, oldSize < n ? oldSize : n);
        __wrap_free(p);
        return q;
    }

    size_t statOld = statSize(p);
    untrack(statOld);
    void* q = __real_realloc(p, n);
    if (!q) {
        track(statOld); // p is still valid
        return nullptr;
    }
    return smallTrack(q);
}

} // extern "C"

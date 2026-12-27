#include "movie.h"
#include <chrono>
#include <mutex>
// host.cpp: guest memory, function dispatch and the program entry.
#include "host.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <deque>
#include <unordered_map>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

uint8_t* G = nullptr;
int g_trace = 0;

static uint32_t g_committed_heap = 0;

void guest_memory_init() {
    const uint64_t size = 1ull << 32;
#ifdef _WIN32
    G = (uint8_t*)VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
#else
    void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    G = (p == MAP_FAILED) ? nullptr : (uint8_t*)p;
#endif
    if (!G) { fprintf(stderr, "cannot reserve 4 GB of address space for the guest\n"); exit(1); }
}

uint32_t guest_committed_end(uint32_t lo, uint32_t cap) {
#ifdef _WIN32
    uint32_t a = lo;
    while (a < cap) { MEMORY_BASIC_INFORMATION mi; if (!VirtualQuery(G + a, &mi, sizeof mi) || mi.State != MEM_COMMIT) break; uint32_t e = (uint32_t)(((uint8_t*)mi.BaseAddress + mi.RegionSize) - G); if (e <= a) break; a = e; }
    return a > cap ? cap : a;
#else
    (void)lo; return cap;
#endif
}
void guest_commit(uint32_t addr, uint32_t size) {
#ifdef _WIN32
    if (!VirtualAlloc(G + addr, size, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "commit failed at %08x\n", addr); exit(1); }
#else
    (void)addr; (void)size;
#endif
}

// ---- guest heap: size classes, header of 16 bytes before each block -----------------------------
struct BlockHdr { uint32_t size; uint32_t cls; uint32_t pad[2]; };
static const uint32_t HEAP_LIVE = 0xA110C8EDu, HEAP_FREED = 0xF4EEF4EEu;   // marks in the block header: a block can only be freed once, and only if we handed it out
static uint32_t g_heap_top = GUEST_HEAP_BASE;
static std::vector<uint32_t> g_free[32];
extern thread_local uint32_t t_ring[256]; extern thread_local unsigned t_ringn;
static const uint32_t HEAP_PAD = 16;   // spare bytes behind every block: the game sometimes writes a few bytes past the end of a block, which on the console hit harmless padding but here would have damaged the next block's header

static int cls_of(uint32_t n) { int k = 5; while ((1u << k) < n) k++; return k; }

uint32_t guest_heap_top() { return g_heap_top; }
uint32_t gmalloc(uint32_t n) {
    if (n == 0) n = 1;
    int k = cls_of(n);
    uint32_t a;
    if (!g_free[k].empty()) { a = g_free[k].back(); g_free[k].pop_back(); static const bool nz = getenv("NMCII_NOZERO") != nullptr; if (!nz) memset(G + a, 0, n); }  // NMCII_NOZERO: debugging   // a reused block comes back clean, like fresh memory on the console: the game never clears some fields and a block that still held old picture data broke loading
    else {
        uint32_t total = 16 + (1u << k) + HEAP_PAD;
        if (g_heap_top + total > GUEST_HEAP_MAX) return 0;
        a = g_heap_top + 16; g_heap_top += total;
        if (g_heap_top > g_committed_heap) {
            if (g_committed_heap == 0) g_committed_heap = GUEST_HEAP_BASE;
            uint32_t want = (g_heap_top + 0xfffff) & ~0xfffffu;
            guest_commit(g_committed_heap, want - g_committed_heap); g_committed_heap = want;
        }
    }
    BlockHdr* h = (BlockHdr*)(G + a - 16); h->size = n; h->cls = k; h->pad[0] = HEAP_LIVE; h->pad[1] = t_ring[(t_ringn - 1) & 255];   // pad[1]: the guest function that was running when the block was taken
    memset(G + a + (1u << k), 0xCD, HEAP_PAD);
    return a;
}
static bool in_heap(uint32_t a) { return a >= GUEST_HEAP_BASE + 16 && a < GUEST_HEAP_MAX; }
void gfree(uint32_t a) { if (!a) return; if (!in_heap(a)) { fprintf(stderr, "[heap] free of a pointer outside the heap: %08x (ignored)\n", a); return; } BlockHdr* h = (BlockHdr*)(G + a - 16);
    if (h->cls < 5 || h->cls >= 32) { static int nd = 0; if (nd++ < 40) { const uint32_t* w = (const uint32_t*)(G + a - 16); fprintf(stderr, "[heap] free of a block with a damaged header: %08x header=%08x %08x %08x %08x, freed near %x %x %x (ignored)\n", a, w[0], w[1], w[2], w[3], t_ring[(t_ringn - 1) & 255], t_ring[(t_ringn - 2) & 255], t_ring[(t_ringn - 3) & 255]); } return; }
    if (h->pad[0] != HEAP_LIVE) { static int n = 0; if (n++ < 40) fprintf(stderr, h->pad[0] == HEAP_FREED ? "[heap] block freed twice: %08x (ignored)\n" : "[heap] free of a pointer that is not a block start: %08x (ignored)\n", a); return; }
    { const uint8_t* tail = G + a + (1u << h->cls); int changed = 0, last = -1; for (int i = 0; i < (int)HEAP_PAD; i++) if (tail[i] != 0xCD) { changed++; last = i; }
      if (changed) { static int nb = 0; if (nb++ < 40) fprintf(stderr, "[heap] block %08x (asked for %u bytes, room for %u) was written past its end by about %u bytes; taken near %x, freed near %x %x\n", a, h->size, 1u << h->cls, (unsigned)(last + 1), h->pad[1], t_ring[(t_ringn - 1) & 255], t_ring[(t_ringn - 2) & 255]); } }
    h->pad[0] = HEAP_FREED; { static const bool poison = getenv("NMCII_POISON") != nullptr; if (poison) memset(G + a, 0xA5, h->size); }   // debugging: stale contents show up at once
    g_free[h->cls].push_back(a); }
uint32_t gsize(uint32_t a) { return a && in_heap(a) ? ((BlockHdr*)(G + a - 16))->size : 0; }
uint32_t grealloc(uint32_t a, uint32_t n) {
    if (!a) return gmalloc(n);
    BlockHdr* h = (BlockHdr*)(G + a - 16);
    if (n <= (1u << h->cls)) { if (n > h->size) memset(G + a + h->size, 0, n - h->size); h->size = n; return a; }
    uint32_t b = gmalloc(n); if (!b) return 0;
    memcpy(G + b, G + a, h->size); gfree(a); return b;
}

std::string wide_to_utf8(const uint16_t* w) {
    std::string s;
    for (; *w; w++) {
        uint32_t u = *w;
        if (u < 0x80) s += (char)u;
        else if (u < 0x800) { s += (char)(0xc0 | (u >> 6)); s += (char)(0x80 | (u & 63)); }
        else { s += (char)(0xe0 | (u >> 12)); s += (char)(0x80 | ((u >> 6) & 63)); s += (char)(0x80 | (u & 63)); }
    }
    return s;
}

// ---- OS replacement registry ---------------------------------------------------------------------
static std::unordered_map<std::string, HleFn>& registry() { static std::unordered_map<std::string, HleFn> m; return m; }
void hle_register(const char* name, HleFn fn) { registry()[name] = fn; }
HleFn hle_find(const char* name) { auto it = registry().find(name); return it == registry().end() ? nullptr : it->second; }

// ---- dispatch ---------------------------------------------------------------------------------
static std::unordered_map<uint32_t, const char*> g_import_names;
static std::unordered_map<uint32_t, HleFn> g_import_fns;
const char* g_cur_name = "";
volatile uint32_t g_last_fn = 0, g_last_pr = 0;
thread_local uint32_t t_ring[256]; thread_local unsigned t_ringn;
thread_local uint64_t t_host_ns = 0, t_slow_ns = 0, t_yield_ns = 0; thread_local const char* t_slow_name = nullptr; thread_local uint32_t t_slow_pr = 0; thread_local bool t_flip_done = false;
static const bool g_hitch = getenv("NMCII_NOHITCH") == nullptr;   // timing every host call costs very little; NMCII_NOHITCH=1 turns the hitch log off
// per host thread state for the watchdog
std::vector<ThreadInfo*> g_threads; static std::mutex g_threads_mx; static thread_local ThreadInfo* t_info = nullptr;
ThreadInfo* thread_info_at(int id) { std::lock_guard<std::mutex> lk(g_threads_mx); for (ThreadInfo* t : g_threads) if (t->id == id) return t; return nullptr; }
static inline ThreadInfo* tinfo() { if (!t_info) { t_info = new ThreadInfo(); std::lock_guard<std::mutex> lk(g_threads_mx); t_info->id = (int)g_threads.size(); t_info->ring = t_ring; t_info->ringn = &t_ringn; g_threads.push_back(t_info); } return t_info; }
   // for the freeze watchdog: last translated function entered, return address of the last host call
static std::unordered_map<std::string, int> g_trace_count;
static uint32_t g_next_stub = 0x03000000;

// A fake guest address that, when called, runs a host function. Used for COM method tables.
uint32_t host_make_stub(const char* name, HleFn fn) {
    uint32_t a = g_next_stub; g_next_stub += 4;
    g_import_names[a] = strdup(name); g_import_fns[a] = fn;
    return a;
}

[[noreturn]] void guest_fault(Cpu& c, uint32_t pc, const char* what) {
    fprintf(stderr, "\nGUEST FAULT at %08x: %s\n r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x\n r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x r13=%08x r14=%08x r15=%08x pr=%08x\n",
            pc, what, c.r[0], c.r[1], c.r[2], c.r[3], c.r[4], c.r[5], c.r[6], c.r[7], c.r[8], c.r[9], c.r[10], c.r[11], c.r[12], c.r[13], c.r[14], c.r[15], c.pr);
    dump_guest_ring(); fflush(stderr);
    exit(2);
}

void dump_guest_ring() { fprintf(stderr, "recent guest calls (oldest first):"); for (unsigned i = 0; i < 256; i++) { uint32_t a = t_ring[(t_ringn + i) & 255]; if (a) fprintf(stderr, " %x", a); } fprintf(stderr, "\n"); }
// Called at the start of the guest functions listed in LIFT_HOOKS when they were translated. True = the host answered.
bool guest_hook(Cpu& c, uint32_t addr) {
    if (addr == 0xd6a04u) {          // the game's movie-status query: follow the host-decoded movie (see movie.h)
        static const bool skip = getenv("NMCII_SKIPMOVIE") != nullptr;      // debugging: end every movie at once
        extern std::string g_last_movie; static const char* pm = getenv("NMCII_PLAYMOVIE");   // debugging: with NMCII_SKIPMOVIE, still play movies whose path contains this text
        if (skip && !(pm && g_last_movie.find(pm) != std::string::npos)) { RET(6); return true; }
        int st = movie_override_state();
        static int last = -9; static unsigned n = 0; ++n;
        if (st != last) { fprintf(stderr, "[movie] GetStat query #%u: host says %d\n", n, st); last = st; }
        if (st >= 0) { RET(st); return true; }
    } else if (addr == 0xd663cu) fprintf(stderr, "[movie] the game is stopping the movie now (%s)\n", movie_describe().c_str());
    return false;
}

struct Imp { HleFn fn; const char* name; int count; uint32_t fcnt = 0; };
static std::unordered_map<uint32_t, Imp*> g_imp;
static inline void call_import(Cpu& c, Imp* ip) {
    g_cur_name = ip->name; g_last_pr = c.pr; { ThreadInfo* ti = tinfo(); ti->name = ip->name; ti->pr = c.pr; ti->calls++; }
    if (g_trace) {
        int k = ++ip->count;
        if (g_trace >= 2) fprintf(stderr, "[call] %s %x %x %x\n", ip->name, c.r[4], c.r[5], c.r[6]);
        else if (k <= 8) fprintf(stderr, "[os] %s(%x, %x, %x, %x)\n", ip->name, c.r[4], c.r[5], c.r[6], c.r[7]);
        else if (k == 9) fprintf(stderr, "[os] %s ... (more calls not shown)\n", ip->name);
    }
    if (g_fprof) ip->fcnt++;
    if (g_hitch) {
        ThreadInfo* ti = tinfo(); const uint32_t pr = c.pr; ti->inhost = true;
        struct InHost { ThreadInfo* t; ~InHost() { t->inhost = false; } } in_host{ ti };   // also cleared when the call ends the thread (ExitThread throws)
        auto t0 = std::chrono::steady_clock::now(); ip->fn(c);
        uint64_t ns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(); ti->inhost = false;
        if (t_flip_done) { t_flip_done = false; t_host_ns = 0; t_slow_ns = 0; t_slow_name = nullptr; }   // that was the Flip call itself: a new frame starts
        else { t_host_ns += ns; if (ns > t_slow_ns) { t_slow_ns = ns; t_slow_name = ip->name; t_slow_pr = pr; } }
    } else ip->fn(c);
}

// ---- function profile: while F8 records, how many times each translated function and each host call ran, frame by frame ----
volatile int g_fprof = 0; uint32_t* g_fcnt = nullptr; static FILE* g_fprof_f = nullptr;
void fprof_start() {
    if (!g_fcnt) g_fcnt = (uint32_t*)calloc(0x80000, sizeof(uint32_t));
    memset(g_fcnt, 0, 0x80000 * sizeof(uint32_t)); for (auto& kv : g_imp) kv.second->fcnt = 0;
    g_fprof_f = fopen("logs/fprof.txt", "w"); g_fprof = g_fprof_f ? 1 : 0;
}
struct FtrvPr { uint32_t pr; uint32_t n; char s[2][480]; };
static std::vector<FtrvPr> g_ftrv_prs;
void fprof_ftrv(uint32_t pr, const float* xf, const float* v, const float* o) {      // per frame: how often each caller used the matrix transform, and the first two samples of each
    FtrvPr* e = nullptr; for (auto& x : g_ftrv_prs) if (x.pr == pr) { e = &x; break; }
    if (!e) { if (g_ftrv_prs.size() >= 12) return; g_ftrv_prs.push_back(FtrvPr{ pr, 0, {{0}, {0}} }); e = &g_ftrv_prs.back(); }
    if (e->n < 2) snprintf(e->s[e->n], sizeof e->s[0], "xf=%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g v=%g,%g,%g,%g o=%g,%g,%g,%g", xf[0], xf[1], xf[2], xf[3], xf[4], xf[5], xf[6], xf[7], xf[8], xf[9], xf[10], xf[11], xf[12], xf[13], xf[14], xf[15], v[0], v[1], v[2], v[3], o[0], o[1], o[2], o[3]);
    e->n++;
}
void fprof_stop() { g_fprof = 0; if (g_fprof_f) { fclose(g_fprof_f); g_fprof_f = nullptr; } }
void fprof_frame(uint64_t flip) {
    if (!g_fprof || !g_fprof_f) return;
    fprintf(g_fprof_f, "F %llu", (unsigned long long)flip);
    for (uint32_t i = 0; i < 0x80000; i++) if (g_fcnt[i]) { fprintf(g_fprof_f, " %x:%u", i << 1, g_fcnt[i]); g_fcnt[i] = 0; }
    for (auto& kv : g_imp) if (kv.second->fcnt) { fprintf(g_fprof_f, " @%s:%u", kv.second->name, kv.second->fcnt); kv.second->fcnt = 0; }
    fprintf(g_fprof_f, "\n");
    for (auto& e : g_ftrv_prs) fprintf(g_fprof_f, "V %x n=%u | %s | %s\n", e.pr, e.n, e.s[0], e.n > 1 ? e.s[1] : "");
    g_ftrv_prs.clear();
}

static thread_local Cpu* t_cpu = nullptr;
std::atomic<bool> g_flip_waiting{false};
uint32_t guest_sp() { return t_cpu ? t_cpu->r[15] : 0; }
void call_guest(Cpu& c, uint32_t addr) {
    t_cpu = &c;
    TRACE_FN(addr);
    if (t_susp && *t_susp > 0) os_block_suspended();     // this thread was suspended by another one
    static unsigned tick = 0;
    // Windows CE gives a thread a long time slice (about 100 ms) before another thread of the same priority runs; the
    // program relies on that. So hand the big lock over by elapsed time, not after a fixed number of calls.
    if ((++tick & 0xff) == 0) {
        static thread_local auto slice_start = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        if (now - slice_start > std::chrono::milliseconds(g_flip_waiting.load(std::memory_order_relaxed) ? 3 : 50)) {
            if (g_gil.others_waiting()) { auto y0 = std::chrono::steady_clock::now(); g_gil.unlock(); g_gil.lock(); t_yield_ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - y0).count(); }
            slice_start = std::chrono::steady_clock::now();
        }
    }
    // OS function already seen? (one hash lookup; this is the hot path for the maths helpers and DirectX calls)
    {
        auto it = g_imp.find(addr);
        if (it != g_imp.end()) { call_import(c, it->second); return; }
    }
    // translated function?
    unsigned lo = 0, hi = g_nfuncs;
    while (lo < hi) { unsigned mid = (lo + hi) / 2; if (g_funcs[mid].addr < addr) lo = mid + 1; else hi = mid; }
    if (lo < g_nfuncs && g_funcs[lo].addr == addr) { g_last_fn = addr; tinfo()->fn = addr; g_funcs[lo].fn(c); return; }
    // OS function, first call: remember it
    auto f = g_import_fns.find(addr);
    if (f != g_import_fns.end()) {
        Imp* ip = new Imp{ f->second, g_import_names[addr], 0 };
        g_imp[addr] = ip; call_import(c, ip); return;
    }
    auto n = g_import_names.find(addr);
    if (n != g_import_names.end()) {
        fprintf(stderr, "\nUNIMPLEMENTED OS FUNCTION: %s\n args r4=%08x r5=%08x r6=%08x r7=%08x  sp=%08x  return to %08x\n", n->second, c.r[4], c.r[5], c.r[6], c.r[7], c.r[15], c.pr);
        fprintf(stderr, " stack: "); for (int i = 0; i < 6; i++) fprintf(stderr, "%08x ", rd32(c.r[15] + 4 * i)); fprintf(stderr, "\n");
        exit(3);
    }
    char buf[64]; snprintf(buf, sizeof buf, "jump to unknown address %08x", addr);
    guest_fault(c, c.pr, buf);
}

int main(int argc, char** argv) {
#ifdef _WIN32
    {   // Windows rounds every Sleep/short wait up to ~15.6 ms unless a finer timer is requested; the game sleeps a few times per frame
        HMODULE wm = LoadLibraryA("winmm.dll");
        if (wm) { typedef UINT (WINAPI *TBP)(UINT); TBP tbp = (TBP)(void*)GetProcAddress(wm, "timeBeginPeriod"); if (tbp) tbp(1); }
    }
#endif
    g_gil.lock();
    if (argc < 2) { fprintf(stderr, "usage: host <memory.bin of the program> [entry hex]\n"); return 1; }
    if (getenv("NC2_TRACE")) g_trace = atoi(getenv("NC2_TRACE"));
    FILE* f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    guest_memory_init();
#ifndef _WIN32
    if (getenv("NMCII_GUARD0")) { mprotect(G, 0x10000, PROT_NONE); mprotect(G + 0xFFFF0000u, 0x10000, PROT_NONE); mprotect(G + GUEST_HEAP_MAX, 0xFFFF0000u - GUEST_HEAP_MAX, PROT_NONE); }   // debugging: make null-pointer reads fault like on Windows
#endif
    guest_commit(0, 0x10000);   // the game reads small addresses (null pointers + offsets) and expects zeros; on Linux the whole space is mapped, on Windows it must be committed
    guest_commit(GUEST_IMAGE_BASE, (uint32_t)((n + 0xfff) & ~0xfff));
    if (fread(G + GUEST_IMAGE_BASE, 1, n, f) != (size_t)n) { fprintf(stderr, "short read\n"); return 1; }
    fclose(f);
    guest_commit(GUEST_STACK_TOP - GUEST_STACK_SIZE, GUEST_STACK_SIZE);
    // Commit the whole guest heap now. The program sometimes writes past the end of a block; on Linux that went
    // unnoticed, on Windows an uncommitted page ends the process without a word.
    guest_commit(GUEST_HEAP_BASE, GUEST_HEAP_MAX - GUEST_HEAP_BASE); g_committed_heap = GUEST_HEAP_MAX;
#ifdef _WIN32
    // The console build of the game sometimes reads a pointer it never filled in (a harmless zero on the Linux build, where all 4 GB are mapped).
    // On Windows only part of the space is committed, so such a read would end the process: commit that page as zeros and let the game carry on.
    AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS* e) -> LONG {
        if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || e->ExceptionRecord->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
        uintptr_t a = (uintptr_t)e->ExceptionRecord->ExceptionInformation[1], base = (uintptr_t)G;
        if (a < base || a - base >= 0x100000000ull) return EXCEPTION_CONTINUE_SEARCH;
        static thread_local uintptr_t last = 0; static thread_local int same = 0;
        uintptr_t page = a & ~(uintptr_t)0xfff; if (page == last) { if (++same > 3) return EXCEPTION_CONTINUE_SEARCH; } else { last = page; same = 0; }
        if (!VirtualAlloc((void*)page, 0x1000, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_SEARCH;
        static volatile LONG n = 0; if (InterlockedIncrement(&n) <= 40) fprintf(stderr, "[guest] %s unmapped guest memory at %08x: page committed as zeros, carrying on\n", e->ExceptionRecord->ExceptionInformation[0] ? "write to" : "read of", (unsigned)(a - base));
        static volatile LONG once = 0;
        if (!InterlockedExchange(&once, 1) && t_cpu) {     // first stray read only: say what the game was doing (debugging)
            uint32_t fa = (uint32_t)(a - base);
            fprintf(stderr, "[guest] first stray read, registers:"); for (int i = 0; i < 16; i++) fprintf(stderr, " r%d=%x", i, t_cpu->r[i]); fprintf(stderr, " pr=%x\n", t_cpu->pr); dump_guest_ring();
            auto sane = [](uint32_t v) { return v >= 0x10000 && v < GUEST_HEAP_MAX - 0x1000 && (v & 3) == 0; };
            for (int i = 0; i < 15; i++) {
                uint32_t o = t_cpu->r[i]; if (!sane(o) || !sane(o + 0x144)) continue;
                uint32_t t = rd32(o + 0x140); if (t != fa && t + 4 != fa && t - 4 != fa) continue;
                uint32_t R = rd32(o + 0x30);
                fprintf(stderr, "[guest] object r%d=%08x (heap block size %u) table field +140=%08x; resource +30=%08x (heap block size %u)", i, o, gsize(o), t, R, sane(R) ? gsize(R) : 0);
                if (sane(R)) fprintf(stderr, ", resource word +16=%08x", rd32(R + 16));
                fprintf(stderr, "\n");
                for (int k = 0; k < 0x5c; k++) { if (k % 8 == 0) fprintf(stderr, "\n  obj+%03x:", k * 4); fprintf(stderr, " %08x", rd32(o + k * 4)); }
                if (sane(R) && sane(R + 0x100)) for (int k = 0; k < 0x40; k++) { if (k % 8 == 0) fprintf(stderr, "\n  res+%03x:", k * 4); fprintf(stderr, " %08x", rd32(R + k * 4)); }
                fprintf(stderr, "\n"); break;
            }
            fflush(stderr);
        }
        return EXCEPTION_CONTINUE_EXECUTION;
    });
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {
        fprintf(stderr, "\nHOST CRASH: code %08lx at host address %p", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
        if (e->ExceptionRecord->NumberParameters >= 2) fprintf(stderr, " (%s guest-space offset %p)", e->ExceptionRecord->ExceptionInformation[0] ? "write to" : "read of", (void*)(e->ExceptionRecord->ExceptionInformation[1] - (ULONG_PTR)G));
        fprintf(stderr, "\n"); if (t_cpu) { fprintf(stderr, "registers:"); for (int i = 0; i < 16; i++) fprintf(stderr, " r%d=%x", i, t_cpu->r[i]); fprintf(stderr, " pr=%x\n", t_cpu->pr); } dump_guest_ring();
        if (t_cpu) { for (int i = 0; i < 16; i++) { uint32_t p = t_cpu->r[i]; if (p >= GUEST_HEAP_BASE && p + 0x200 < GUEST_HEAP_MAX && (p & 3) == 0) { fprintf(stderr, "memory at r%d=%08x:", i, p); for (int k = 0; k < 0x80; k++) { if (k % 8 == 0) fprintf(stderr, "\n  +%03x:", k * 4); fprintf(stderr, " %08x", rd32(p + k * 4)); } fprintf(stderr, "\n"); break; } } }
        ; fflush(stderr); return EXCEPTION_EXECUTE_HANDLER; });
#endif
    hle_init_all();
    com_init();
    for (unsigned i = 0; i < g_nimports; i++) {
        std::string nm = g_imports[i].name;
        if (nm.rfind("coredll.dll!", 0) == 0) nm = nm.substr(12);
        g_import_names[g_imports[i].addr] = g_imports[i].name;
        HleFn fn = hle_find(nm.c_str());
        if (fn) g_import_fns[g_imports[i].addr] = fn;
    }
    uint32_t entry = argc > 2 ? (uint32_t)strtoul(argv[2], nullptr, 16) : 0xd6050;
    Cpu c; memset(&c, 0, sizeof c);
    c.r[15] = GUEST_STACK_TOP - 16;
    c.r[4] = GUEST_IMAGE_BASE; c.r[7] = 1;
    uint32_t cmd = gmalloc(8); wr16(cmd, 0); c.r[6] = cmd;
    fprintf(stderr, "starting at %08x\n", entry);
    call_guest(c, entry);
    fprintf(stderr, "entry returned %d\n", (int)c.r[0]);
    return (int)c.r[0];
}

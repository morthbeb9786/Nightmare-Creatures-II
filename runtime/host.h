// host.h: what the host side (memory, OS replacement functions) offers to the rest of the runtime.
// Our own code; nothing from any game.
#pragma once
#include <vector>
#include "sh4rt.h"
#include <string>
#include <mutex>
#include <condition_variable>

// The "big lock": only one guest thread runs at a time. It is fair (first come, first served) so a thread that never
// waits cannot starve the others; running threads hand it over now and then (see call_guest).
struct FairLock {
    std::mutex m; std::condition_variable cv; unsigned long long next = 0, serving = 0;
    void lock() { std::unique_lock<std::mutex> l(m); unsigned long long t = next++; cv.wait(l, [&] { return t == serving; }); }
    void unlock() { std::lock_guard<std::mutex> l(m); serving++; cv.notify_all(); }
    bool others_waiting() { std::lock_guard<std::mutex> l(m); return next > serving + 1; }
};
extern FairLock g_gil;
#include <atomic>
extern std::atomic<bool> g_flip_waiting;   // the render thread is back from its frame wait and wants the lock: other threads give way after a few ms

// guest memory layout
// first address >= lo (capped) that is not committed guest memory; used by the debug trace so it never reads a gap
uint32_t guest_committed_end(uint32_t lo, uint32_t cap);
uint32_t guest_sp();   // the current guest thread's stack pointer (0 if unknown), for the debug watch
constexpr uint32_t GUEST_IMAGE_BASE = 0x00010000;
constexpr uint32_t GUEST_STACK_TOP  = 0x00500000;   // main thread stack grows down from here
constexpr uint32_t GUEST_STACK_SIZE = 0x00100000;
constexpr uint32_t GUEST_HEAP_BASE  = 0x02000000;
constexpr uint32_t GUEST_HEAP_MAX   = 0x10000000;

void guest_memory_init();
void guest_commit(uint32_t addr, uint32_t size);

// guest heap
uint32_t guest_heap_top();
uint32_t gmalloc(uint32_t size);
void     gfree(uint32_t addr);
uint32_t gsize(uint32_t addr);
uint32_t grealloc(uint32_t addr, uint32_t size);

// strings in guest memory
static inline char*     gstr(uint32_t a)  { return (char*)(G + a); }
static inline uint16_t* gwstr(uint32_t a) { return (uint16_t*)(G + a); }
std::string wide_to_utf8(const uint16_t* w);

// OS replacement functions
typedef void (*HleFn)(Cpu&);
void hle_register(const char* name, HleFn fn);
HleFn hle_find(const char* name);
void hle_init_all();            // registers every implemented function

// argument helpers: r4..r7 then the stack (stack args start at r15+0 for the callee)
#define ARG(i) (c.r[4 + (i)])
// arguments after the fourth are on the stack, above a 16 byte area the caller reserves for r4-r7
#define STACKARG(i) (rd32(c.r[15] + 16 + 4 * (i)))
#define RET(v) (c.r[0] = (uint32_t)(v))

// COM objects for the DirectX style interfaces (com.cpp)
extern volatile uint32_t g_last_fn, g_last_pr;
struct ThreadInfo { int id = 0; const char* name = ""; volatile uint32_t pr = 0, fn = 0; volatile uint64_t calls = 0; uint32_t* ring = nullptr; unsigned* ringn = nullptr; volatile bool inhost = false; };
void fcount_enable(); uint32_t fcount_get(uint32_t addr);   // always-on counters of game function entries (used by the rumble) and how often one ran
extern std::vector<ThreadInfo*> g_threads;
extern const char* g_cur_name;                       // name of the host function being called
uint32_t host_make_stub(const char* name, HleFn fn); // fake guest address that runs a host function
void com_init();                                     // registers the DirectX / Maple / firmware entry points
uint32_t guest_call(Cpu& c, uint32_t fn, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0, uint32_t a4 = 0, uint32_t a5 = 0);

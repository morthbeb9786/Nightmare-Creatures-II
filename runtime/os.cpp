// os.cpp: threads, events, files and the C library pieces the program needs. Our own code.
// Guest threads are real host threads, but only one runs guest code at a time (the "big lock");
// the lock is released while a thread sleeps or waits.
#include "host.h"
#include <mutex>
#include <condition_variable>
#include <thread>
#include <memory>
#include <map>
#include <deque>
#include <functional>
#include <filesystem>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <ctime>
namespace fs = std::filesystem;

FairLock g_gil;
struct Unlocked { Unlocked() { g_gil.unlock(); } ~Unlocked() { g_gil.lock(); } };
struct ThreadExit { uint32_t code; };

// ---- handles -------------------------------------------------------------------------------------------------
struct Obj {
    enum Kind { Event, Thread, Mutex, File, Find } kind;
    // event / thread / mutex state
    bool signaled = false, manual = false, finished = false, owned = false;
    uint32_t exit_code = 259;
    bool blocked = false;                             // waiting in a host wait (event, sleep, critical section)
    int suspend = 0;                                  // thread suspend count (SuspendThread / ResumeThread)
    bool wake_pending = false;                        // ResumeThread arrived while the thread was running (see os_ResumeThread)
    std::shared_ptr<std::thread> th;
    // file
    FILE* fp = nullptr;
    // find
    std::vector<std::string> names; size_t pos = 0;
};
static std::map<uint32_t, std::shared_ptr<Obj>> g_handles;
static uint32_t g_next_h = 0x04000000;
static std::condition_variable_any g_cv;   // used with g_gil
thread_local void* t_self_obj = nullptr;
struct BlockScope {                                   // marks the current guest thread as not runnable while it waits
    Obj* o; BlockScope() : o((Obj*)t_self_obj) { if (o) { o->blocked = true; g_cv.notify_all(); } }
    ~BlockScope() { if (o) o->blocked = false; }
};
static uint32_t new_handle(std::shared_ptr<Obj> o) { uint32_t h = g_next_h; g_next_h += 4; g_handles[h] = o; return h; }
static std::shared_ptr<Obj> get_handle(uint32_t h) { auto i = g_handles.find(h); return i == g_handles.end() ? nullptr : i->second; }

// ---- sleep and waiting --------------------------------------------------------------------------------------
static void os_Sleep(Cpu& c) {
    uint32_t ms = ARG(0);
    BlockScope bs; Unlocked u;
    std::this_thread::sleep_for(std::chrono::milliseconds(ms ? ms : 1));
}
static void os_CreateEventW(Cpu& c) {
    auto o = std::make_shared<Obj>(); o->kind = Obj::Event; o->manual = ARG(1) != 0; o->signaled = ARG(2) != 0;
    uint32_t h = new_handle(o);
    if (getenv("NMCII_WAITLOG")) fprintf(stderr, "[evt] create h=%08x manual=%u init=%u from %08x\n", h, ARG(1), ARG(2), c.pr);
    RET(h);
}
static void os_EventModify(Cpu& c) {
    auto o = get_handle(ARG(0)); if (!o) { RET(0); return; }
    uint32_t f = ARG(1);                              // 1 pulse, 2 reset, 3 set
    if (getenv("NMCII_WAITLOG")) { static int n = 0; if (n++ < 60) fprintf(stderr, "[evt] modify h=%08x f=%u from %08x\n", ARG(0), f, c.pr); }
    if (f == 2) o->signaled = false; else { o->signaled = true; g_cv.notify_all(); if (f == 1) { /* pulse: waiters are woken by notify; clear for manual */ if (!o->manual) {} } }
    RET(1);
}
static bool ready(Obj& o) {
    switch (o.kind) {
    case Obj::Event: return o.signaled;
    case Obj::Thread: return o.finished;
    case Obj::Mutex: return !o.owned;
    default: return true;
    }
}
static void take(Obj& o) { if (o.kind == Obj::Event && !o.manual) o.signaled = false; if (o.kind == Obj::Mutex) o.owned = true; }
static void os_WaitForSingleObject(Cpu& c) {
    auto o = get_handle(ARG(0)); uint32_t ms = ARG(1);
    if (!o) { RET(0xffffffff); return; }
    if (ready(*o)) { take(*o); RET(0); return; }
    if (ms == 0) { RET(0x102); return; }
    if (getenv("NMCII_WAITLOG")) { static int n = 0; if (n++ < 60) fprintf(stderr, "[evt] wait h=%08x ms=%u from %08x\n", ARG(0), ms, c.pr); }
    bool ok = true; BlockScope bs;
    if (ms == 0xffffffff) { g_cv.wait(g_gil, [&] { return ready(*o); }); }
    else ok = g_cv.wait_for(g_gil, std::chrono::milliseconds(ms), [&] { return ready(*o); });
    if (ok) { take(*o); RET(0); } else RET(0x102);
}
static void os_CreateMutexW(Cpu& c) { auto o = std::make_shared<Obj>(); o->kind = Obj::Mutex; o->owned = ARG(1) != 0; RET(new_handle(o)); }
void os_signal_event(uint32_t h) { auto o = get_handle(h); if (o && o->kind == Obj::Event) { o->signaled = true; g_cv.notify_all(); } }
static void os_CloseHandle(Cpu& c) {
    auto o = get_handle(ARG(0)); if (o && o->fp) fclose(o->fp);
    g_handles.erase(ARG(0)); RET(1);
}

// ---- critical sections ---------------------------------------------------------------------------------------
// Real, recursive critical sections keyed by the guest address. Guest threads are time-sliced by the big lock, so
// without these two threads could interleave inside a protected region and trample each other's buffers.
struct CritSec { const void* owner = nullptr; int count = 0; std::deque<const void*> waiting; uint32_t where[6] = {0}; };
static std::map<uint32_t, CritSec> g_cs;
static thread_local char t_thread_tag;
thread_local int t_cs_held = 0;               // critical sections this thread currently owns (a suspend waits until it owns none)
static void os_InitCS(Cpu& c) { g_cs[ARG(0)] = CritSec(); }
static void os_DeleteCS(Cpu& c) { g_cs.erase(ARG(0)); }
static void note_where(CritSec& cs) { for (int k = 0; k < 6; k++) cs.where[k] = t_ring[(t_ringn - 6 + k) & 255]; }
// Ownership is handed straight to the longest waiting thread when the section is released, so a thread that
// leaves and immediately re-enters in a loop cannot starve the others.
static void os_EnterCS(Cpu& c) {
    uint32_t a = ARG(0); const void* me = &t_thread_tag;
    CritSec& cs = g_cs[a];
    if (cs.owner == me) { cs.count++; t_cs_held++; return; }
    if (!cs.owner) { cs.owner = me; cs.count = 1; t_cs_held++; note_where(cs); return; }
    cs.waiting.push_back(me); BlockScope bs;
    if (!g_cv.wait_for(g_gil, std::chrono::seconds(5), [&] { return g_cs[a].owner == me; })) {
        CritSec& o = g_cs[a];
        fprintf(stderr, "[cs] a thread has waited 5 s for critical section %08x (count %d, taken in guest functions:", a, o.count);
        for (int k = 0; k < 6; k++) if (o.where[k]) fprintf(stderr, " %x", o.where[k]);
        fprintf(stderr, ")\n"); dump_guest_ring();
        g_cv.wait(g_gil, [&] { return g_cs[a].owner == me; });
    }
    t_cs_held++;
}
static void os_LeaveCS(Cpu& c) {
    auto i = g_cs.find(ARG(0)); if (i == g_cs.end()) return;
    CritSec& cs = i->second;
    if (cs.owner != &t_thread_tag) return;
    if (t_cs_held > 0) t_cs_held--;
    if (--cs.count > 0) return;
    if (!cs.waiting.empty()) { cs.owner = cs.waiting.front(); cs.waiting.pop_front(); cs.count = 1; note_where(cs); g_cv.notify_all(); }
    else { cs.owner = nullptr; cs.count = 0; }
}

// ---- threads -------------------------------------------------------------------------------------------------
thread_local volatile int* t_susp = nullptr;

// Called (with the big lock held) by a thread that was suspended: wait until the count drops to zero.
void os_block_suspended() {
    Obj* o = (Obj*)t_self_obj; if (!o) return;
    if (t_cs_held > 0) return;                       // suspended while inside a critical section: stop at the next safe point after it
    g_cv.wait(g_gil, [&] { return o->suspend <= 0; });
}
static void thread_main(std::shared_ptr<Obj> o, uint32_t start, uint32_t param, uint32_t stack_top) {
    std::lock_guard<FairLock> lk(g_gil);
    t_susp = &o->suspend; t_self_obj = o.get();
    Cpu t; memset(&t, 0, sizeof t);
    t.r[15] = stack_top - 16; t.r[4] = param;
    try { call_guest(t, start); o->exit_code = t.r[0]; } catch (ThreadExit& e) { o->exit_code = e.code; }
    o->finished = true; g_cv.notify_all();
}
static std::map<uint32_t, std::function<void()>> g_pending;   // threads created suspended
static void os_CreateThread(Cpu& c) {
    uint32_t start = ARG(2), param = ARG(3), flags = STACKARG(0), tidp = STACKARG(1);
    uint32_t ssz = ARG(1) ? ARG(1) : 0x40000; if (ssz < 0x10000) ssz = 0x10000;
    uint32_t stack = gmalloc(ssz);
    auto o = std::make_shared<Obj>(); o->kind = Obj::Thread;
    uint32_t h = new_handle(o);
    if (tidp) wr32(tidp, h);
    fprintf(stderr, "[os] CreateThread start=%08x param=%08x flags=%x -> handle %x\n", start, param, flags, h);
    // CREATE_SUSPENDED (4): start later from ResumeThread
    auto launch = [o, start, param, stack, ssz] { o->th = std::make_shared<std::thread>(thread_main, o, start, param, stack + ssz); o->th->detach(); };
    if (flags & 4) g_pending[h] = launch; else launch();
    RET(h);
}
// A resumed worker thread runs (up to a short limit) until it suspends itself, waits or ends, before the thread that
// resumed it carries on. The program's loader thread and its callers are written as if that were so, and it makes the
// order of their file reads the same every run.
static void yield_to(std::shared_ptr<Obj> o) {
    BlockScope bs;
    g_cv.wait_for(g_gil, std::chrono::milliseconds(500), [&] { return o->suspend > 0 || o->finished || o->blocked; });
}
static void os_ResumeThread(Cpu& c) {
    auto i = g_pending.find(ARG(0));
    if (i != g_pending.end()) { auto f = i->second; auto self = get_handle(ARG(0)); g_pending.erase(i); f(); RET(1); if (self) yield_to(self); return; }
    auto o = get_handle(ARG(0));
    if (!o || o->kind != Obj::Thread) { RET(0xffffffff); return; }
    int prev = o->suspend; if (o->suspend > 0) o->suspend--;
    // The game's worker threads (sound commands) are woken with ResumeThread and put themselves to sleep with SuspendThread. On the console the
    // worker ran at once when it was resumed, so a wake-up could never be missed. With real host threads the worker may still be busy when the
    // wake-up arrives; remember it, so the worker's next self-suspend returns straight away (it then scans for new work again).
    if (prev == 0) o->wake_pending = true;
    g_cv.notify_all(); RET((uint32_t)prev);
    if (prev > 0 && o->suspend == 0) yield_to(o);
}
static void os_SuspendThread(Cpu& c) {
    auto o = get_handle(ARG(0));
    if (!o || o->kind != Obj::Thread) { RET(0xffffffff); return; }
    if (o.get() == t_self_obj && o->wake_pending && o->suspend == 0) { o->wake_pending = false; RET(0); return; }
    int prev = o->suspend++; RET((uint32_t)prev);
    g_cv.notify_all();      // whoever resumed this thread is waiting in yield_to for exactly this; without the wake-up it sat out its whole 500 ms timeout (a visible stutter)
    if (o.get() == t_self_obj) { int h = t_cs_held; t_cs_held = 0; os_block_suspended(); t_cs_held = h; }      // a thread suspending itself stops right here
}
static void os_ExitThread(Cpu& c) { throw ThreadExit{ARG(0)}; }
static void os_GetExitCodeThread(Cpu& c) { auto o = get_handle(ARG(0)); if (o) wr32(ARG(1), o->finished ? o->exit_code : 259); RET(o ? 1 : 0); }
static void os_ret0(Cpu& c) { RET(0); }
static void os_ret1(Cpu& c) { RET(1); }

// ---- time ---------------------------------------------------------------------------------------------------
static void os_GetLocalTime(Cpu& c) {
    time_t t = time(nullptr); struct tm* m = localtime(&t); uint32_t p = ARG(0);
    uint16_t v[8] = { (uint16_t)(m->tm_year + 1900), (uint16_t)(m->tm_mon + 1), (uint16_t)m->tm_wday, (uint16_t)m->tm_mday, (uint16_t)m->tm_hour, (uint16_t)m->tm_min, (uint16_t)m->tm_sec, 0 };
    for (int i = 0; i < 8; i++) wr16(p + 2 * i, v[i]);
}
static void os_GlobalMemoryStatus(Cpu& c) {
    uint32_t p = ARG(0); wr32(p, 32); wr32(p + 4, 0); wr32(p + 8, 24u << 20); wr32(p + 12, 16u << 20); wr32(p + 16, 0); wr32(p + 20, 0); wr32(p + 24, 0x2000000); wr32(p + 28, 0x1000000);
}
static void os_IsBadReadPtr(Cpu& c) { RET(ARG(0) == 0 || ARG(0) >= 0xFFFF0000u ? 1 : 0); }

// ---- files ------------------------------------------------------------------------------------------------------
// The game's own files live in the unpacked disc folder (NMCII_DISC). A guest path is matched there ignoring case.
#include "movie.h"
static std::string g_disc;
static std::string ci_resolve(const std::string& root, const std::string& rel) {
    fs::path cur(root);
    size_t i = 0;
    while (i < rel.size()) {
        size_t j = rel.find_first_of("\\/", i); if (j == std::string::npos) j = rel.size();
        std::string part = rel.substr(i, j - i); i = j + 1;
        if (part.empty() || part == ".") continue;
        std::error_code ec; fs::path nx = cur / part;
        if (!fs::exists(nx, ec)) {
            bool found = false;
            for (auto& e : fs::directory_iterator(cur, ec)) {
                std::string n = e.path().filename().string();
                if (n.size() == part.size() && std::equal(n.begin(), n.end(), part.begin(), [](char a, char b) { return tolower(a) == tolower(b); })) { nx = e.path(); found = true; break; }
            }
            if (!found) return "";
        }
        cur = nx;
    }
    return cur.string();
}
static std::string map_path(const std::string& p) {
    if (g_disc.empty()) { const char* d = getenv("NMCII_DISC"); g_disc = d ? d : "."; }
    std::string r = p;
    for (const char* pre : { "\\cd-rom\\", "\\cdrom\\", "cd-rom\\" }) {
        size_t n = strlen(pre);
        if (r.size() > n && std::equal(pre, pre + n, r.begin(), [](char a, char b) { return tolower(a) == tolower(b); })) { r = r.substr(n); break; }
    }
    return ci_resolve(g_disc, r);
}

static std::string wstr_to_utf8(uint32_t a) { return wide_to_utf8(gwstr(a)); }
static void os_CreateFileW(Cpu& c) {
    std::string name = wstr_to_utf8(ARG(0)); uint32_t access = ARG(1), disp = ARG(3);
    std::string p = map_path(name);
    fprintf(stderr, "[file] open %s -> %s\n", name.c_str(), p.empty() ? "(not found)" : p.c_str());
    if (name.find("MENU.LVL") != std::string::npos) g_mathlog_from = (long)g_mathflip + 120;   // debugging aid, see sh4rt.h
    { std::string u = name; for (auto& ch : u) ch = (char)toupper((unsigned char)ch); if (!p.empty() && u.size() > 4 && u.compare(u.size() - 4, 4, ".SFD") == 0) movie_note_open(p); }
    if (p.empty() || (access & 0x40000000)) { RET(0xffffffff); return; }     // read only for now
    FILE* fp = fopen(p.c_str(), "rb"); if (!fp) { RET(0xffffffff); return; }
    auto o = std::make_shared<Obj>(); o->kind = Obj::File; o->fp = fp; (void)disp;
    RET(new_handle(o));
}
// DeviceIoControl: the game asks the CD drive about the disc (control codes 0x2d4800, 0x25038 ...). There is no drive here,
// so every request succeeds with no data; the output buffer is zeroed.
static void os_DeviceIoControl(Cpu& c) {
    uint32_t code = ARG(1), outp = STACKARG(0), outsz = STACKARG(1), retp = STACKARG(2);
    static int n = 0; if (n++ < 20) fprintf(stderr, "[ioctl] handle %08x code %08x in=%08x/%u out=%08x/%u\n", ARG(0), code, ARG(2), ARG(3), outp, outsz);
    if (outp && outsz && outsz < 0x100000) memset(G + outp, 0, outsz);
    if (retp) wr32(retp, 0);
    RET(1);
}
static void os_ReadFile(Cpu& c) {
    auto o = get_handle(ARG(0)); if (!o || !o->fp) { RET(0); return; }
    uint32_t n = ARG(2); std::vector<uint8_t> tmp(n);
    size_t got;
    if (uint32_t ov0 = STACKARG(0)) {        // the game passes the file offset in the OVERLAPPED structure (Offset, OffsetHigh)
        long long off = (long long)rd32(ov0 + 8) | ((long long)rd32(ov0 + 12) << 32);
        if (!getenv("NMCII_IGNORE_OV_OFFSET")) { fseek(o->fp, (long)off, SEEK_SET); got = fread(tmp.data(), 1, n, o->fp); goto done; }
    }
    if (getenv("NMCII_PERTHREAD_POS")) {                  // experiment: every thread keeps its own read position per file
        static std::map<std::pair<uint32_t, const void*>, long> pos;
        auto key = std::make_pair(ARG(0), (const void*)&t_thread_tag);
        if (!pos.count(key) && atoi(getenv("NMCII_PERTHREAD_POS")) == 2) {   // mode 2: a thread's first read starts where the latest read of the file ended
            long start = 0; for (auto& kv : pos) if (kv.first.first == ARG(0)) start = std::max(start, kv.second);
            pos[key] = start;
        }
        long& p = pos[key];
        fseek(o->fp, p, SEEK_SET); got = fread(tmp.data(), 1, n, o->fp); p += (long)got;
    } else got = fread(tmp.data(), 1, n, o->fp);
    done:
    if (getenv("NMCII_READLOG")) fprintf(stderr, "[read] thread %p h=%x want=%x got=%zx buf=%x first=%02x%02x%02x%02x %02x%02x%02x%02x\n", (void*)&t_thread_tag, ARG(0), n, got, ARG(1), got>0?tmp[0]:0, got>1?tmp[1]:0, got>2?tmp[2]:0, got>3?tmp[3]:0, got>4?tmp[4]:0, got>5?tmp[5]:0, got>6?tmp[6]:0, got>7?tmp[7]:0);
    if (getenv("NMCII_READLOG") && STACKARG(0)) { uint32_t ov = STACKARG(0); fprintf(stderr, "[read]   overlapped=%x: %08x %08x %08x %08x %08x\n", ov, rd32(ov), rd32(ov + 4), rd32(ov + 8), rd32(ov + 12), rd32(ov + 16)); }
    memcpy(G + ARG(1), tmp.data(), got);
    if (ARG(3)) wr32(ARG(3), (uint32_t)got);
    if (uint32_t ov = STACKARG(0)) {                     // overlapped read: it completes at once
        wr32(ov, 0); wr32(ov + 4, (uint32_t)got);       // Internal (status), InternalHigh (bytes transferred)
        if (uint32_t ev = rd32(ov + 16)) os_signal_event(ev);
    }
    RET(1);
}
static void os_GetOverlappedResult(Cpu& c) {             // GetOverlappedResult(file, overlapped, &bytes, wait)
    uint32_t ov = ARG(1); if (ARG(2)) wr32(ARG(2), ov ? rd32(ov + 4) : 0); RET(1);
}
static void os_WriteFile(Cpu& c) { if (STACKARG(0)) wr32(STACKARG(0), ARG(2)); if (ARG(3)) wr32(ARG(3), ARG(2)); RET(1); }
static void os_SetFilePointer(Cpu& c) {
    auto o = get_handle(ARG(0)); if (!o || !o->fp) { RET(0xffffffff); return; }
    if (getenv("NMCII_READLOG")) fprintf(stderr, "[seek] thread %p h=%x offset=%d whence=%u\n", (void*)&t_thread_tag, ARG(0), (int32_t)ARG(1), ARG(3));
    int whence = ARG(3) == 0 ? SEEK_SET : ARG(3) == 1 ? SEEK_CUR : SEEK_END;
    fseek(o->fp, (int32_t)ARG(1), whence); RET((uint32_t)ftell(o->fp));
}
static void os_GetFileSize(Cpu& c) {
    auto o = get_handle(ARG(0)); if (!o || !o->fp) { RET(0xffffffff); return; }
    long cur = ftell(o->fp); fseek(o->fp, 0, SEEK_END); long n = ftell(o->fp); fseek(o->fp, cur, SEEK_SET);
    if (ARG(1)) wr32(ARG(1), 0); RET((uint32_t)n);
}
static void os_GetFileInformationByHandle(Cpu& c) {
    auto o = get_handle(ARG(0)); if (!o || !o->fp) { RET(0); return; }
    long cur = ftell(o->fp); fseek(o->fp, 0, SEEK_END); long n = ftell(o->fp); fseek(o->fp, cur, SEEK_SET);
    uint32_t p = ARG(1); memset(G + p, 0, 52); wr32(p + 32, 0); wr32(p + 36, (uint32_t)n); wr32(p + 40, 1); RET(1);
}
static void os_FindFirstFileW(Cpu& c) {
    std::string pat = wstr_to_utf8(ARG(0));
    size_t k = pat.find_last_of("\\/"); std::string dir = k == std::string::npos ? "" : pat.substr(0, k), mask = k == std::string::npos ? pat : pat.substr(k + 1);
    std::string d = map_path(dir.empty() ? "\\" : dir);
    auto o = std::make_shared<Obj>(); o->kind = Obj::Find;
    std::error_code ec;
    if (!d.empty()) for (auto& e : fs::directory_iterator(d, ec)) {
        std::string n = e.path().filename().string();
        auto match = [&](const std::string& m, const std::string& s) { std::function<bool(size_t, size_t)> f = [&](size_t i, size_t j) -> bool { if (i == m.size()) return j == s.size(); if (m[i] == '*') return f(i + 1, j) || (j < s.size() && f(i, j + 1)); return j < s.size() && (m[i] == '?' || tolower(m[i]) == tolower(s[j])) && f(i + 1, j + 1); }; return f(0, 0); };
        if (match(mask, n)) o->names.push_back(n + (e.is_directory() ? "/" : "") + "|" + std::to_string(e.is_directory() ? 0 : (uint64_t)e.file_size()));
    }
    fprintf(stderr, "[file] find %s -> %zu entries\n", pat.c_str(), o->names.size());
    if (o->names.empty()) { RET(0xffffffff); return; }
    uint32_t h = new_handle(o);
    // fill the first entry
    auto fill = [&](uint32_t p) {
        std::string e = o->names[o->pos++]; size_t bar = e.rfind('|'); uint64_t sz = strtoull(e.c_str() + bar + 1, nullptr, 10); std::string n = e.substr(0, bar);
        bool dir = !n.empty() && n.back() == '/'; if (dir) n.pop_back();
        memset(G + p, 0, 4 + 8 * 3 + 4 * 5 + 2 * 260); wr32(p, dir ? 0x10 : 0x80); wr32(p + 28, (uint32_t)(sz >> 32)); wr32(p + 32, (uint32_t)sz);   // WIN32_FIND_DATA: size high at 28, low at 32
        for (size_t i = 0; i < n.size() && i < 259; i++) wr16(p + 40 + 2 * i, (uint8_t)n[i]);
    };
    fill(ARG(1)); RET(h);
}
static void os_FindNextFileW(Cpu& c) {
    auto o = get_handle(ARG(0)); if (!o || o->pos >= o->names.size()) { RET(0); return; }
    uint32_t p = ARG(1); std::string e = o->names[o->pos++]; size_t bar = e.rfind('|'); uint64_t sz = strtoull(e.c_str() + bar + 1, nullptr, 10); std::string n = e.substr(0, bar);
    bool dir = !n.empty() && n.back() == '/'; if (dir) n.pop_back();
    memset(G + p, 0, 4 + 8 * 3 + 4 * 5 + 2 * 260); wr32(p, dir ? 0x10 : 0x80); wr32(p + 28, (uint32_t)(sz >> 32)); wr32(p + 32, (uint32_t)sz);   // WIN32_FIND_DATA: size high at 28, low at 32
    for (size_t i = 0; i < n.size() && i < 259; i++) wr16(p + 40 + 2 * i, (uint8_t)n[i]);
    RET(1);
}

// ---- C library: formatted text -------------------------------------------------------------------------------------
// Variable arguments are a plain list of 32 bit words: r4..r7 first, then the stack (a va_list is a pointer to such a list).
typedef std::function<uint32_t()> NextWord;
static std::string do_format(const std::string& f, const std::function<std::string(uint32_t)>& rdstr, bool wide, NextWord next) {
    std::string out; char tmp[512];
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] != '%') { out += f[i]; continue; }
        std::string spec = "%"; i++;
        while (i < f.size() && strchr("-+ #0", f[i])) spec += f[i++];
        if (i < f.size() && f[i] == '*') { spec += std::to_string((int)next()); i++; } else while (i < f.size() && isdigit((unsigned char)f[i])) spec += f[i++];
        if (i < f.size() && f[i] == '.') { spec += f[i++]; if (i < f.size() && f[i] == '*') { spec += std::to_string((int)next()); i++; } else while (i < f.size() && isdigit((unsigned char)f[i])) spec += f[i++]; }
        bool hmod = false, lmod = false;
        while (i < f.size() && strchr("hlLIw", f[i])) { if (f[i] == 'h') hmod = true; if (f[i] == 'l' || f[i] == 'w') lmod = true; i++; }
        if (i >= f.size()) break;
        char ch = f[i];
        switch (ch) {
        case '%': out += '%'; break;
        case 'd': case 'i': snprintf(tmp, sizeof tmp, (spec + "d").c_str(), (int)next()); out += tmp; break;
        case 'u': case 'x': case 'X': case 'o': snprintf(tmp, sizeof tmp, (spec + ch).c_str(), next()); out += tmp; break;
        case 'c': { uint32_t v = next(); out += (char)v; break; }
        case 'p': snprintf(tmp, sizeof tmp, "%08x", next()); out += tmp; break;
        case 'f': case 'e': case 'g': case 'E': case 'G': { uint32_t lo = next(), hi = next(); uint64_t b = ((uint64_t)hi << 32) | lo; double d; memcpy(&d, &b, 8); snprintf(tmp, sizeof tmp, (spec + ch).c_str(), d); out += tmp; break; }
        case 's': case 'S': {
            uint32_t a = next(); std::string s;
            bool w = (ch == 's') ? (wide ? !hmod : lmod) : (wide ? false : true);
            if (!a) s = "(null)";
            else if (w) s = wide_to_utf8(gwstr(a)); else s = rdstr(a);
            snprintf(tmp, sizeof tmp, (spec + "s").c_str(), s.c_str()); out += tmp; break; }
        default: out += spec; out += ch;
        }
    }
    return out;
}
static std::string narrow_at(uint32_t a) { return std::string(gstr(a)); }
static NextWord reg_args(Cpu& c, int first) {   // first = index of the first variable argument (0 = r4)
    auto idx = std::make_shared<int>(first);
    uint32_t sp = c.r[15]; uint32_t r[4] = { c.r[4], c.r[5], c.r[6], c.r[7] };
    return [idx, sp, r]() -> uint32_t { int i = (*idx)++; return i < 4 ? r[i] : rd32(sp + 16 + 4 * (i - 4)); };
}
static NextWord list_args(uint32_t p) { auto q = std::make_shared<uint32_t>(p); return [q]() -> uint32_t { uint32_t v = rd32(*q); *q += 4; return v; }; }
static void put_narrow(uint32_t dst, const std::string& s, uint32_t max = 0xffffffff) { size_t n = std::min<size_t>(s.size(), max); memcpy(G + dst, s.data(), n); if (n < max) G[dst + n] = 0; }
static void put_wide(uint32_t dst, const std::string& s, uint32_t max = 0xffffffff) { size_t n = std::min<size_t>(s.size(), max); for (size_t i = 0; i < n; i++) wr16(dst + 2 * i, (uint8_t)s[i]); if (n < max) wr16(dst + 2 * n, 0); }
static void os_sprintf(Cpu& c)    { std::string s = do_format(narrow_at(ARG(1)), narrow_at, false, reg_args(c, 2)); put_narrow(ARG(0), s); RET(s.size()); }
static void os_vsprintf(Cpu& c)   { std::string s = do_format(narrow_at(ARG(1)), narrow_at, false, list_args(ARG(2))); put_narrow(ARG(0), s); RET(s.size()); }
static void os_vsnprintf(Cpu& c)  { std::string s = do_format(narrow_at(ARG(2)), narrow_at, false, list_args(ARG(3))); put_narrow(ARG(0), s, ARG(1)); RET(s.size()); }
static void os_swprintf(Cpu& c)   { std::string s = do_format(wide_to_utf8(gwstr(ARG(1))), narrow_at, true, reg_args(c, 2)); put_wide(ARG(0), s); RET(s.size()); }
static void os_vswprintf(Cpu& c)  { std::string s = do_format(wide_to_utf8(gwstr(ARG(1))), narrow_at, true, list_args(ARG(2))); put_wide(ARG(0), s); RET(s.size()); }
static void os_wsprintfW(Cpu& c)  { os_swprintf(c); }
static void os_wvsprintfW(Cpu& c) { os_vswprintf(c); }

// ---- C library: files and misc ----------------------------------------------------------------------------------------
static void os_fopen(Cpu& c) {
    std::string name = narrow_at(ARG(0)), mode = narrow_at(ARG(1));
    std::string p = map_path(name);
    fprintf(stderr, "[file] fopen %s (%s) -> %s\n", name.c_str(), mode.c_str(), p.empty() ? "(not found)" : p.c_str());
    if (p.empty() || mode.find('w') != std::string::npos || mode.find('a') != std::string::npos) { RET(0); return; }
    FILE* fp = fopen(p.c_str(), "rb"); if (!fp) { RET(0); return; }
    auto o = std::make_shared<Obj>(); o->kind = Obj::File; o->fp = fp; RET(new_handle(o));
}
static void os_fclose(Cpu& c) { auto o = get_handle(ARG(0)); if (o && o->fp) fclose(o->fp); g_handles.erase(ARG(0)); RET(0); }
static void os_fread(Cpu& c) {
    auto o = get_handle(ARG(3)); if (!o || !o->fp) { RET(0); return; }
    size_t sz = ARG(1), n = ARG(2); std::vector<uint8_t> tmp(sz * n); size_t got = fread(tmp.data(), sz, n, o->fp);
    memcpy(G + ARG(0), tmp.data(), got * sz); RET(got);
}
static void os_feof(Cpu& c) { auto o = get_handle(ARG(0)); RET(!o || !o->fp || feof(o->fp)); }
static void os_fputs(Cpu& c) { RET(1); }
static void os_fprintf(Cpu& c) { RET(0); }
static void os_qsort(Cpu& c) {
    uint32_t base = ARG(0), n = ARG(1), sz = ARG(2), cmp = ARG(3);
    std::vector<std::vector<uint8_t>> items(n, std::vector<uint8_t>(sz));
    for (uint32_t i = 0; i < n; i++) memcpy(items[i].data(), G + base + i * sz, sz);
    uint32_t sa = gmalloc(sz * 2), sb = sa + sz;
    std::stable_sort(items.begin(), items.end(), [&](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        memcpy(G + sa, a.data(), sz); memcpy(G + sb, b.data(), sz);
        return (int32_t)guest_call(c, cmp, sa, sb) < 0; });
    gfree(sa);
    for (uint32_t i = 0; i < n; i++) memcpy(G + base + i * sz, items[i].data(), sz);
}
static void os_mbstowcs(Cpu& c) { uint32_t d = ARG(0), s = ARG(1), n = ARG(2); uint32_t i = 0; if (!d) { RET(strlen(gstr(s))); return; } for (; i < n && G[s + i]; i++) wr16(d + 2 * i, G[s + i]); if (i < n) wr16(d + 2 * i, 0); RET(i); }
static void os_wcstombs(Cpu& c) { uint32_t d = ARG(0), s = ARG(1), n = ARG(2); uint32_t i = 0; if (!d) { uint32_t k = 0; while (rd16(s + 2 * k)) k++; RET(k); return; } for (; i < n && rd16(s + 2 * i); i++) { uint16_t w = rd16(s + 2 * i); G[d + i] = w < 256 ? w : '?'; } if (i < n) G[d + i] = 0; RET(i); }
static void os_iswctype(Cpu& c) { RET(0); }
static void os_sscanf(Cpu& c) {   // only the plain forms the game is likely to use: %d %x %f %s
    std::string in = narrow_at(ARG(0)), f = narrow_at(ARG(1)); auto next = reg_args(c, 2); size_t p = 0; int n = 0;
    for (size_t i = 0; i < f.size(); i++) {
        if (isspace((unsigned char)f[i])) { while (p < in.size() && isspace((unsigned char)in[p])) p++; continue; }
        if (f[i] != '%') { if (p < in.size() && in[p] == f[i]) { p++; continue; } break; }
        i++; while (i < f.size() && (isdigit((unsigned char)f[i]) || f[i] == 'l')) i++;
        if (i >= f.size()) break; char ch = f[i];
        while (p < in.size() && isspace((unsigned char)in[p])) p++;
        const char* s = in.c_str() + p; char* e = nullptr;
        if (ch == 'd' || ch == 'i') { long v = strtol(s, &e, 10); if (e == s) break; wr32(next(), (uint32_t)v); }
        else if (ch == 'x') { long v = strtol(s, &e, 16); if (e == s) break; wr32(next(), (uint32_t)v); }
        else if (ch == 'u') { unsigned long v = strtoul(s, &e, 10); if (e == s) break; wr32(next(), (uint32_t)v); }
        else if (ch == 'f') { float v = strtof(s, &e); if (e == s) break; uint32_t b; memcpy(&b, &v, 4); wr32(next(), b); }
        else if (ch == 's') { uint32_t d = next(); size_t k = 0; while (p + k < in.size() && !isspace((unsigned char)in[p + k])) { G[d + k] = in[p + k]; k++; } if (!k) break; G[d + k] = 0; e = (char*)s + k; }
        else break;
        p = e - in.c_str(); n++;
    }
    RET(n);
}

void os_init() {
    struct { const char* n; HleFn f; } t[] = {
        {"Sleep", os_Sleep}, {"CreateEventW", os_CreateEventW}, {"EventModify", os_EventModify}, {"WaitForSingleObject", os_WaitForSingleObject},
        {"CreateMutexW", os_CreateMutexW}, {"CloseHandle", os_CloseHandle}, {"AFS_Unmount", os_CloseHandle}, {"CreateThread", os_CreateThread}, {"ResumeThread", os_ResumeThread},
        {"SuspendThread", os_SuspendThread}, {"InitializeCriticalSection", os_InitCS}, {"DeleteCriticalSection", os_DeleteCS}, {"EnterCriticalSection", os_EnterCS}, {"LeaveCriticalSection", os_LeaveCS}, {"SetThreadPriority", os_ret1}, {"TerminateThread", os_ret1}, {"ExitThread", os_ExitThread}, {"GetExitCodeThread", os_GetExitCodeThread},
        {"GetLocalTime", os_GetLocalTime}, {"GlobalMemoryStatus", os_GlobalMemoryStatus}, {"IsBadReadPtr", os_IsBadReadPtr},
        {"DeviceIoControl", os_DeviceIoControl}, {"CreateFileW", os_CreateFileW}, {"ReadFile", os_ReadFile}, {"GetOverlappedResult", os_GetOverlappedResult}, {"WriteFile", os_WriteFile}, {"SetFilePointer", os_SetFilePointer}, {"GetFileSize", os_GetFileSize},
        {"GetFileInformationByHandle", os_GetFileInformationByHandle}, {"FindFirstFileW", os_FindFirstFileW}, {"FindNextFileW", os_FindNextFileW}, {"FindClose", os_CloseHandle},
        {"sprintf", os_sprintf}, {"vsprintf", os_vsprintf}, {"_vsnprintf", os_vsnprintf}, {"swprintf", os_swprintf}, {"vswprintf", os_vswprintf},
        {"wsprintfW", os_wsprintfW}, {"wvsprintfW", os_wvsprintfW}, {"sscanf", os_sscanf},
        {"fopen", os_fopen}, {"fclose", os_fclose}, {"fread", os_fread}, {"feof", os_feof}, {"fputs", os_fputs}, {"fprintf", os_fprintf},
        {"qsort", os_qsort}, {"mbstowcs", os_mbstowcs}, {"wcstombs", os_wcstombs}, {"iswctype", os_iswctype},
    };
    for (auto& e : t) hle_register(e.n, e.f);
}

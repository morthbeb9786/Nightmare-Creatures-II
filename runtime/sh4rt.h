// sh4rt.h: the small runtime that translated SH-4 code runs against.
// Guest memory is one flat 32 bit address space; G points at guest address 0.
// This file is our own code and contains nothing from any game.
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <cstdlib>

struct Cpu {
    uint32_t r[16];
    uint32_t pr, gbr, vbr, mach, macl, fpul, fpscr;
    uint32_t t, s, q, m;      // SR flags kept as 0/1 values
    float fr[16];             // active floating point bank
    float xf[16];             // the other bank
};

extern uint8_t* G;            // base of guest memory

// --- guest memory ------------------------------------------------------------------------------
static inline uint8_t  rd8 (uint32_t a) { return G[a]; }
static inline uint16_t rd16(uint32_t a) { uint16_t v; memcpy(&v, G + a, 2); return v; }
static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, G + a, 4); return v; }
// Debug watch (see watch.txt): a store into [g_wlo, g_wlo+g_wlen) is logged with the functions that were running. Normally g_wlen is 0.
extern uint32_t g_wlo, g_wlen; void watch_hit(uint32_t a, uint32_t v, int size);
static inline void wr8 (uint32_t a, uint32_t v) { if (a - g_wlo < g_wlen) watch_hit(a, v, 1); G[a] = (uint8_t)v; }
static inline void wr16(uint32_t a, uint32_t v) { if (a - g_wlo < g_wlen) watch_hit(a, v, 2); uint16_t x = (uint16_t)v; memcpy(G + a, &x, 2); }
static inline void wr32(uint32_t a, uint32_t v) { if (a - g_wlo < g_wlen) watch_hit(a, v, 4); memcpy(G + a, &v, 4); }
static inline uint32_t ld8s (uint32_t a) { return (uint32_t)(int32_t)(int8_t)rd8(a); }
static inline uint32_t ld16s(uint32_t a) { return (uint32_t)(int32_t)(int16_t)rd16(a); }
static inline float    ldf(uint32_t a) { float f; memcpy(&f, G + a, 4); return f; }
static inline void     stf(uint32_t a, float f) { if (a - g_wlo < g_wlen) { uint32_t u; memcpy(&u, &f, 4); watch_hit(a, u, 4); } memcpy(G + a, &f, 4); }

static inline uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline float    u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

// --- calls and faults -------------------------------------------------------------------------
// Call or tail-call a guest address that is not known at translation time. Looks the address up in
// the table of translated functions and of host (replacement) functions.
void call_guest(Cpu& c, uint32_t addr);
[[noreturn]] void guest_fault(Cpu& c, uint32_t pc, const char* what);

// Remembers the last functions entered on this thread so a crash report can name where it happened.
extern thread_local uint32_t t_ring[256]; extern thread_local unsigned t_ringn;
bool guest_hook(Cpu& c, uint32_t addr);   // host replacement for selected guest functions (see LIFT_HOOKS)
void fprof_ftrv(uint32_t pr, const float* xf, const float* v, const float* o);   // samples of the matrix transform, while F8 records
extern volatile int g_fprof; extern uint32_t* g_fcnt;   // function profile, only while F8 is recording (see fprof_* in host.cpp)
#define TRACE_FN(a) (t_ring[t_ringn++ & 255] = (a), (g_fprof ? (void)++g_fcnt[((a) >> 1) & 0x7ffff] : (void)0))
void dump_guest_ring();
extern thread_local volatile int* t_susp; void os_block_suspended();

struct GuestFunc { uint32_t addr; void (*fn)(Cpu&); };
extern const GuestFunc g_funcs[];     // every translated function, sorted by address
extern const unsigned g_nfuncs;

struct HostImport { uint32_t addr; const char* name; };
extern const HostImport g_imports[];  // the OS functions the program imports (module!name)
extern const unsigned g_nimports;

// --- integer helpers ----------------------------------------------------------------------------
static inline void op_div0s(Cpu& c, uint32_t rm, uint32_t rn) { c.q = rn >> 31; c.m = rm >> 31; c.t = c.q ^ c.m; }
static inline void op_div0u(Cpu& c) { c.q = c.m = c.t = 0; }
static inline void op_div1(Cpu& c, uint32_t rm, uint32_t& rn) {
    uint32_t old_q = c.q, tmp0, tmp1;
    c.q = rn >> 31;
    rn = (rn << 1) | c.t;
    if (old_q == 0) {
        if (c.m == 0) { tmp0 = rn; rn -= rm; tmp1 = rn > tmp0; c.q = (c.q == 0) ? tmp1 : !tmp1; }
        else          { tmp0 = rn; rn += rm; tmp1 = rn < tmp0; c.q = (c.q == 0) ? !tmp1 : tmp1; }
    } else {
        if (c.m == 0) { tmp0 = rn; rn += rm; tmp1 = rn < tmp0; c.q = (c.q == 0) ? tmp1 : !tmp1; }
        else          { tmp0 = rn; rn -= rm; tmp1 = rn > tmp0; c.q = (c.q == 0) ? !tmp1 : tmp1; }
    }
    c.t = (c.q == c.m);
}
static inline void op_addc(Cpu& c, uint32_t rm, uint32_t& rn) {
    uint32_t t0 = rn, t1 = rn + rm; rn = t1 + c.t; c.t = (t0 > t1) | (t1 > rn);
}
static inline void op_subc(Cpu& c, uint32_t rm, uint32_t& rn) {
    uint32_t t0 = rn, t1 = rn - rm; rn = t1 - c.t; c.t = (t0 < t1) | (t1 < rn);
}
static inline void op_addv(Cpu& c, uint32_t rm, uint32_t& rn) {
    uint32_t s = rn + rm; c.t = ((~(rn ^ rm)) & (rn ^ s)) >> 31; rn = s;
}
static inline void op_subv(Cpu& c, uint32_t rm, uint32_t& rn) {
    uint32_t d = rn - rm; c.t = ((rn ^ rm) & (rn ^ d)) >> 31; rn = d;
}
static inline void op_negc(Cpu& c, uint32_t rm, uint32_t& rn) {
    uint32_t t = 0 - rm; rn = t - c.t; c.t = (0 < t) | (t < rn);
}
static inline void op_shad(uint32_t rm, uint32_t& rn) {
    int32_t s = (int32_t)rm;
    if (s >= 0) rn <<= (rm & 31);
    else { uint32_t k = (0 - rm) & 31; rn = k ? (uint32_t)((int32_t)rn >> k) : ((int32_t)rn < 0 ? 0xffffffffu : 0); }
}
static inline void op_shld(uint32_t rm, uint32_t& rn) {
    int32_t s = (int32_t)rm;
    if (s >= 0) rn <<= (rm & 31);
    else { uint32_t k = (0 - rm) & 31; rn = k ? rn >> k : 0; }
}
static inline void op_dmuls(Cpu& c, uint32_t rm, uint32_t rn) {
    int64_t p = (int64_t)(int32_t)rm * (int64_t)(int32_t)rn; c.mach = (uint32_t)((uint64_t)p >> 32); c.macl = (uint32_t)p;
}
static inline void op_dmulu(Cpu& c, uint32_t rm, uint32_t rn) {
    uint64_t p = (uint64_t)rm * (uint64_t)rn; c.mach = (uint32_t)(p >> 32); c.macl = (uint32_t)p;
}
static inline void op_macl(Cpu& c, uint32_t& rm, uint32_t& rn) {
    int64_t prod = (int64_t)(int32_t)rd32(rn) * (int64_t)(int32_t)rd32(rm);
    rn += 4; rm += 4;
    int64_t acc = (int64_t)(((uint64_t)c.mach << 32) | c.macl);
    int64_t sum = (int64_t)((uint64_t)acc + (uint64_t)prod);
    if (c.s) {
        const int64_t lim = (int64_t)1 << 47;
        bool ovf = ((acc ^ prod) >= 0) && ((acc ^ sum) < 0);
        if (ovf) sum = acc < 0 ? -lim : lim - 1;
        else if (sum > lim - 1) sum = lim - 1; else if (sum < -lim) sum = -lim;
    }
    c.mach = (uint32_t)((uint64_t)sum >> 32); c.macl = (uint32_t)sum;
}
static inline void op_macw(Cpu& c, uint32_t& rm, uint32_t& rn) {
    int32_t prod = (int32_t)(int16_t)rd16(rn) * (int32_t)(int16_t)rd16(rm);
    rn += 2; rm += 2;
    if (c.s) {
        int64_t sum = (int64_t)(int32_t)c.macl + prod;
        if (sum > 0x7fffffffLL) { sum = 0x7fffffffLL; c.mach |= 1; }
        else if (sum < -0x80000000LL) { sum = -0x80000000LL; c.mach |= 1; }
        c.macl = (uint32_t)sum;
    } else {
        int64_t acc = (int64_t)(((uint64_t)c.mach << 32) | c.macl) + prod;
        c.mach = (uint32_t)((uint64_t)acc >> 32); c.macl = (uint32_t)acc;
    }
}
static inline uint32_t op_sr(const Cpu& c) { return (c.t) | (c.s << 1) | (c.q << 8) | (c.m << 9) | 0x40000000u; }

// --- floating point ---------------------------------------------------------------------------
// Double precision registers: DRn is the pair FR(n), FR(n+1), FR(n) holding the high word.
// (Tried the opposite word order in native33: every level vertex came out NaN, so this order is the right one.)
static inline float* fbank(Cpu& c, int reg) { return (reg & 1) ? c.xf : c.fr; }
static inline double get_dr(Cpu& c, int reg) {
    float* b = fbank(c, reg); int n = reg & 14;
    uint64_t u = ((uint64_t)f2u(b[n]) << 32) | f2u(b[n + 1]); double d; memcpy(&d, &u, 8); return d;
}
static inline void set_dr(Cpu& c, int reg, double d) {
    float* b = fbank(c, reg); int n = reg & 14; uint64_t u; memcpy(&u, &d, 8);
    b[n] = u2f((uint32_t)(u >> 32)); b[n + 1] = u2f((uint32_t)u);
}
// 64-bit moves keep memory order: FR(n) <- word at a, FR(n+1) <- word at a+4 (the game loads whole matrices into XD registers this way,
// and the same matrices elsewhere with plain 32-bit loads). The register layout of a double (FR(n) = high word) is unchanged, see get_dr.
// DRn (doubles): the two words are swapped on load/store, so a little endian double lands as {FRn = high word, FRn+1 = low word}.
// XDn (matrix loads, reg odd): the game fills whole 4x4 matrices with these and needs them in memory order, no swap.
// NMCII_FMOV64 selects how the 64-bit register moves order the two words (a debugging switch while the right rule is being settled):
//   0 = always swap (the original behaviour), 1 = swap DRn but not XDn (default), 2 = never swap
inline int g_fmov64 = []{ const char* e = getenv("NMCII_FMOV64"); return e ? atoi(e) : 1; }();
static inline void fld64(Cpu& c, int reg, uint32_t a) { float* b = fbank(c, reg); int n = reg & 14; bool sw = g_fmov64 == 0 || (g_fmov64 == 1 && !(reg & 1)); if (sw) { b[n] = ldf(a + 4); b[n + 1] = ldf(a); } else { b[n] = ldf(a); b[n + 1] = ldf(a + 4); } }
static inline void fst64(Cpu& c, int reg, uint32_t a) { float* b = fbank(c, reg); int n = reg & 14; bool sw = g_fmov64 == 0 || (g_fmov64 == 1 && !(reg & 1)); if (sw) { stf(a, b[n + 1]); stf(a + 4, b[n]); } else { stf(a, b[n]); stf(a + 4, b[n + 1]); } }
static inline void fmov64(Cpu& c, int dst, int src) {
    float* d = fbank(c, dst); float* s = fbank(c, src); int dn = dst & 14, sn = src & 14;
    float h = s[sn], l = s[sn + 1]; d[dn] = h; d[dn + 1] = l;
}
static inline uint32_t op_ftrc(double v) {
    if (v != v) return 0x80000000u;
    if (v >= 2147483648.0) return 0x7fffffffu;
    if (v <= -2147483648.0) return 0x80000000u;
    return (uint32_t)(int32_t)v;
}
// ---- debugging aid: log sin/cos and math calls shortly after the menu data is opened (NMCII_MATHLOG=1) ----
inline uint64_t g_mathflip = 0;
inline long g_mathlog_from = -1;
inline int g_mathlog_n = 0;
inline bool mathlog_armed() {
    static const bool arm = getenv("NMCII_MATHLOG") != nullptr;
    return arm && g_mathlog_from >= 0 && (long)g_mathflip >= g_mathlog_from;
}
inline bool mathlog_on() { return mathlog_armed() && g_mathlog_n < 40; }

inline int g_ftrv_n = 0, g_fipr_n = 0;
inline float g_ftrv_last[16] = {};
static inline void op_fipr(Cpu& c, int m, int n) {
    float s = c.fr[m] * c.fr[n] + c.fr[m + 1] * c.fr[n + 1] + c.fr[m + 2] * c.fr[n + 2] + c.fr[m + 3] * c.fr[n + 3];
    if (mathlog_armed() && g_fipr_n < 120) { g_fipr_n++; fprintf(stderr, "[fipr] pr=%08x (%g %g %g %g) . (%g %g %g %g) = %g\n", c.pr, c.fr[m], c.fr[m + 1], c.fr[m + 2], c.fr[m + 3], c.fr[n], c.fr[n + 1], c.fr[n + 2], c.fr[n + 3], s); }
    c.fr[n + 3] = s;
}
static inline void op_ftrv(Cpu& c, int n) {
    float v[4] = { c.fr[n], c.fr[n + 1], c.fr[n + 2], c.fr[n + 3] };
    if (mathlog_armed() && g_ftrv_n < 150 && memcmp(g_ftrv_last, c.xf, sizeof(g_ftrv_last)) != 0) {
        memcpy(g_ftrv_last, c.xf, sizeof(g_ftrv_last)); g_ftrv_n++;
        fprintf(stderr, "[ftrv] pr=%08x XMTRX cols: (%g %g %g %g) (%g %g %g %g) (%g %g %g %g) (%g %g %g %g)  v=(%g %g %g %g)\n", c.pr,
            c.xf[0], c.xf[1], c.xf[2], c.xf[3], c.xf[4], c.xf[5], c.xf[6], c.xf[7], c.xf[8], c.xf[9], c.xf[10], c.xf[11], c.xf[12], c.xf[13], c.xf[14], c.xf[15], v[0], v[1], v[2], v[3]);
    }
    for (int i = 0; i < 4; i++) c.fr[n + i] = c.xf[i] * v[0] + c.xf[4 + i] * v[1] + c.xf[8 + i] * v[2] + c.xf[12 + i] * v[3];
    if (g_fprof) fprof_ftrv(c.pr, c.xf, v, &c.fr[n]);
}
static inline void op_fsca(Cpu& c, int n) {
    double a = (double)(c.fpul & 0xffff) * (6.283185307179586 / 65536.0);
    c.fr[n] = (float)sin(a); c.fr[n + 1] = (float)cos(a);
    if (mathlog_on()) { g_mathlog_n++; fprintf(stderr, "[fsca] flip %llu pc_pr=%08x fpul=%08x n=%d sin=%f cos=%f\n", (unsigned long long)g_mathflip, c.pr, c.fpul, n, c.fr[n], c.fr[n + 1]); }
}
static inline void op_frchg(Cpu& c) { for (int i = 0; i < 16; i++) { float t = c.fr[i]; c.fr[i] = c.xf[i]; c.xf[i] = t; } c.fpscr ^= 1u << 21; }

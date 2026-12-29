#ifndef W3_CTX_H
#define W3_CTX_H
// State of an emulated x86-64 thread and the helpers that the C written by recomp/lifter.py uses.
//
// Generated code never names a register's storage: G(ax) is a 64-bit general register, X(n) and
// Y(n) the low and high halves of ymm n. How they are kept is decided here, not in the lifter.
//
// Memory: P/Q are plain loads and stores (the thread's own stack), L/S are ordered like on x86
// (TSO: no load or store passes an earlier load, no store passes an earlier store). W3_ORDER says how:
//   W3_ORDER_SIGBUS  ldapr/stlr; one that crosses a 16-byte boundary traps and runtime/unaligned.c
//                    does it (about 2 us)
//   W3_ORDER_CHECK   ldapr/stlr when the access stays inside 16 bytes, else two steps with fences;
//                    the default
//   W3_ORDER_FENCE   ldr then dmb ishld, dmb ishst then str: any alignment, no check
//   W3_ORDER_MIXED   loads as in CHECK, stores as in FENCE: stlr waits for earlier loads too, which
//                    ldapr already gives, so a store needs to wait only for earlier stores
//   W3_ORDER_PLAIN   no order at all, only for measurements (W3_PLAIN_MEM means the same)
//
// Floating point: build with W3_CFLAGS of recomp/build.py (no contraction, no errno). The
// thread must run with FPCR.AH set where the CPU has it (w3_set_mxcsr does that); then NaNs come out
// like on x86. Without it only the sign and payload of NaNs differ.
#pragma once
#include <arm_neon.h>
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef float f32; typedef double f64;
typedef unsigned __int128 u128; typedef __int128 s128;
typedef uint32x4_t V;

#define W3_IMAGE_BASE 0x10040000000ull
#define IMG W3_IMAGE_BASE

typedef struct Ctx {
    u64 ax, cx, dx, bx, sp, bp, si, di, r8, r9, r10, r11, r12, r13, r14, r15;
    V x[16], y[16];
    u64 rip;                 // set on exit by code lifted in block mode
    u64 teb;                 // what gs: points at
    u8 cf, pf, zf, sf, of;   // only in block mode: flags do not cross functions
    u32 mxcsr;
    f64 st[8]; u32 top;      // x87, used by the CRT's fmod only
    u64 x86_pc;              // last x86 RVA stamped inside a __try scope; 0 outside
} Ctx;

typedef void Fn(Ctx *);

// ---- registers as arguments (Lifter.args, regs.ARGS in recomp/regs.py). Every lifted function then has
// this one signature, so that calls through pointers work too. preserve_none passes all of them in
// processor registers. rax and rsp come back in registers, the rest through the context.
typedef struct { u64 ax, sp; } W3Ret;
#define W3_PN __attribute__((preserve_none))
#define W3_PARAMS Ctx *c, u64 R_ax, u64 R_cx, u64 R_dx, u64 R_r8, u64 R_r9, u64 R_sp, u64 R_bx, u64 R_bp, u64 R_si, u64 R_di, \
                  u64 R_r12, u64 R_r13, u64 R_r14, u64 R_r15, u64 w3_to
typedef W3_PN W3Ret FnArgs(W3_PARAMS);
#define W3_ARG_MASK 0xF3FF  // regs.ARG_MASK
#define W3_SPILL c->ax = R_ax; c->cx = R_cx; c->dx = R_dx; c->r8 = R_r8; c->r9 = R_r9; c->sp = R_sp; c->bx = R_bx; c->bp = R_bp; \
                 c->si = R_si; c->di = R_di; c->r12 = R_r12; c->r13 = R_r13; c->r14 = R_r14; c->r15 = R_r15;
// An argument the callee does not read: whatever is in the register. An uninitialized variable would be undefined behavior.
static inline u64 w3_any(void) { u64 v; __asm__("" : "=r"(v)); return v; }
#define W3_ANY w3_any()
// All arguments from the context. One load each: an ldp right after two single stores waits for them.
#define W3_ONE(r) (*(volatile u64 *)&c->r)
#define W3_FROM_CTX c, W3_ONE(ax), W3_ONE(cx), W3_ONE(dx), W3_ONE(r8), W3_ONE(r9), W3_ONE(sp), W3_ONE(bx), W3_ONE(bp), W3_ONE(si), \
                    W3_ONE(di), W3_ONE(r12), W3_ONE(r13), W3_ONE(r14), W3_ONE(r15)

#ifdef __cplusplus
extern "C" {
#endif
void w3_red(Ctx *, u64 rva, const char *what) __attribute__((noreturn, cold));
void w3_call(Ctx *, u64 target);              // call through a pointer
void w3_jump(Ctx *);                          // tail jump to c->rip
W3_PN W3Ret w3_call_args(W3_PARAMS);          // call or tail jump through a pointer to w3_to (Lifter.args)
void w3_cpuid(Ctx *);
void w3_xgetbv(Ctx *);
void w3_set_mxcsr(Ctx *, u32);
u32 w3_get_mxcsr(Ctx *);
#ifdef __cplusplus
}
#endif

#define G(r) (c->r)
#define X(n) (c->x[n])
#define Y(n) (c->y[n])
#define TAIL __attribute__((musttail))
#define RED(rva, what) w3_red(c, rva, what)

// ---- memory
#define W3_MEM(w) \
    typedef u##w __attribute__((may_alias, aligned(1))) mu##w; typedef u##w __attribute__((may_alias)) ma##w; \
    static inline u##w P##w(u64 a) { return *(const mu##w *)a; } \
    static inline void Q##w(u64 a, u##w v) { *(mu##w *)a = v; }
W3_MEM(8) W3_MEM(16) W3_MEM(32) W3_MEM(64)
static inline V P128(u64 a) { return (V)vld1q_u8((const u8 *)a); }
static inline void Q128(u64 a, V v) { vst1q_u8((u8 *)a, (uint8x16_t)v); }
#define W3_ORDER_PLAIN 0
#define W3_ORDER_SIGBUS 1
#define W3_ORDER_CHECK 2
#define W3_ORDER_FENCE 3
#define W3_ORDER_MIXED 4
#if defined(W3_PLAIN_MEM) && !defined(W3_ORDER)
#define W3_ORDER W3_ORDER_PLAIN
#endif
#ifndef W3_ORDER
#define W3_ORDER W3_ORDER_CHECK
#endif
#if W3_ORDER == W3_ORDER_PLAIN
#define W3_ORD(w) static inline u##w L##w(u64 a) { return P##w(a); } static inline void S##w(u64 a, u##w v) { Q##w(a, v); }
#elif W3_ORDER == W3_ORDER_SIGBUS
#define W3_ORD(w) \
    static inline u##w L##w(u64 a) { return __atomic_load_n((const ma##w *)a, __ATOMIC_ACQUIRE); } \
    static inline void S##w(u64 a, u##w v) { __atomic_store_n((ma##w *)a, v, __ATOMIC_RELEASE); }
#elif W3_ORDER == W3_ORDER_CHECK || W3_ORDER == W3_ORDER_MIXED
// Inside 16 bytes ldapr and stlr take any alignment (FEAT_LSE2). Across, like runtime/unaligned.c:
// x86 does not make such an access atomic either, only ordered. The slow way stays inline: as a
// call it costs LZ4 2.6 times more, because the hot loop must then keep its registers across it.
static inline u64 w3_split_load(u64 a, u32 n) {
    u64 v = 0; memcpy(&v, (const void *)a, n); __atomic_thread_fence(__ATOMIC_ACQUIRE); return v; }
static inline void w3_split_store(u64 a, u64 v, u32 n) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST); memcpy((void *)a, &v, n); }
#define W3_FAST(a, w) __builtin_expect(((a) & 15) + w / 8 <= 16, 1)
#if W3_ORDER == W3_ORDER_CHECK
#define W3_ORD(w) \
    static inline u##w L##w(u64 a) { \
        return W3_FAST(a, w) ? __atomic_load_n((const ma##w *)a, __ATOMIC_ACQUIRE) : (u##w)w3_split_load(a, w / 8); } \
    static inline void S##w(u64 a, u##w v) { \
        if (W3_FAST(a, w)) __atomic_store_n((ma##w *)a, v, __ATOMIC_RELEASE); else w3_split_store(a, v, w / 8); }
#else
#define W3_ORD(w) \
    static inline u##w L##w(u64 a) { \
        return W3_FAST(a, w) ? __atomic_load_n((const ma##w *)a, __ATOMIC_ACQUIRE) : (u##w)w3_split_load(a, w / 8); } \
    static inline void S##w(u64 a, u##w v) { __asm__ volatile("dmb ishst" ::: "memory"); Q##w(a, v); }
#endif
#elif W3_ORDER == W3_ORDER_FENCE
// dmb ishld after a load orders it before every later load and store; dmb ishst before a store
// orders every earlier store. Together that is TSO.
#define W3_ORD(w) \
    static inline u##w L##w(u64 a) { u##w v = P##w(a); __asm__ volatile("dmb ishld" ::: "memory"); return v; } \
    static inline void S##w(u64 a, u##w v) { __asm__ volatile("dmb ishst" ::: "memory"); Q##w(a, v); }
#else
#error unknown W3_ORDER
#endif
W3_ORD(8) W3_ORD(16) W3_ORD(32) W3_ORD(64)
#if W3_ORDER == W3_ORDER_PLAIN
static inline V L128(u64 a) { return P128(a); }
static inline void S128(u64 a, V v) { Q128(a, v); }
#else
// x86 does not promise that 16 bytes move at once, so two ordered halves are enough
static inline V L128(u64 a) { uint64x2_t v = vdupq_n_u64(L64(a)); v[1] = L64(a + 8); return (V)v; }
static inline void S128(u64 a, V v) { S64(a, ((uint64x2_t)v)[0]); S64(a + 8, ((uint64x2_t)v)[1]); }
#endif
// ---- memory without x86 order: instructions that the compiler's volatile metadata covers and does not list
// (recomp/volatile_metadata.py), and functions in Lifter.weak. Volatile, because the source may have meant more
// than it said: every access stays, once, in program order for clang, so that a loop waiting for another
// thread still ends. W3_FULL_ORDER gives them x86 order again, to find out whether one of them needed it.
#ifdef W3_FULL_ORDER
#define W3_WEAK(w) \
    static inline u##w WL##w(u64 a) { return L##w(a); } \
    static inline void WS##w(u64 a, u##w v) { S##w(a, v); }
static inline V WL128(u64 a) { return L128(a); }
static inline void WS128(u64 a, V v) { S128(a, v); }
#else
#define W3_WEAK(w) \
    static inline u##w WL##w(u64 a) { return *(const volatile mu##w *)a; } \
    static inline void WS##w(u64 a, u##w v) { *(volatile mu##w *)a = v; }
typedef uint8x16_t __attribute__((may_alias, aligned(1))) muV;
static inline V WL128(u64 a) { return (V)*(const volatile muV *)a; }
static inline void WS128(u64 a, V v) { *(volatile muV *)a = (uint8x16_t)v; }
#endif
W3_WEAK(8) W3_WEAK(16) W3_WEAK(32) W3_WEAK(64)
// The border of a function in Lifter.weak. Outside, the order of x86 holds: IN keeps the function's stores behind
// every earlier store (earlier loads are ordered by themselves), OUT keeps its loads ahead of everything later (a
// later ordered store waits by itself).
#define W3_WEAK_IN __asm__ volatile("dmb ishst" ::: "memory");
#define W3_WEAK_OUT __asm__ volatile("dmb ishld" ::: "memory");
#define FENCE() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define RMW(w, op, a, v) __atomic_##op((ma##w *)(a), (u##w)(v), __ATOMIC_SEQ_CST)
// A failed cmpxchg is still a full barrier on x86; casal without its store is not.
#define CAS(w, a, expected, v) (__atomic_compare_exchange_n((ma##w *)(a), expected, (u##w)(v), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) ? 1 : (FENCE(), 0))
// Memory xchg. Yield on an unchanged swap is off: it hits every memory xchg, and the spinlock
// measurement does not show a gain. W3_SPIN_YIELD turns the hint on for later measurements.
#ifdef W3_SPIN_YIELD
#define W3_XCHG(w, a, v) ({ u##w _w = (u##w)(v), _g = RMW(w, exchange_n, a, _w); if (_g == _w) __builtin_arm_yield(); _g; })
#else
#define W3_XCHG(w, a, v) RMW(w, exchange_n, a, v)
#endif

static inline f32 f32_(u32 v) { f32 r; memcpy(&r, &v, 4); return r; }
static inline f64 f64_(u64 v) { f64 r; memcpy(&r, &v, 8); return r; }
static inline u32 bits32(f32 v) { u32 r; memcpy(&r, &v, 4); return r; }
static inline u64 bits64(f64 v) { u64 r; memcpy(&r, &v, 8); return r; }

// ---- integer
#define PAR(r) (!__builtin_parity((u8)(r)))
static inline u64 w3_div128(Ctx *c, u64 rva, u64 hi, u64 lo, u64 d, u64 *rem) {
    if (__builtin_expect(hi >= d, 0)) RED(rva, "#DE in div");
    if (__builtin_expect(!hi, 1)) { *rem = lo % d; return lo / d; }
    u128 n = (u128)hi << 64 | lo;
    *rem = (u64)(n % d);
    return (u64)(n / d);
}
static inline s64 w3_idiv128(Ctx *c, u64 rva, u64 hi, u64 lo, s64 d, s64 *rem) {
    s128 n = (s128)((u128)hi << 64 | lo);
    if (!d || (d == -1 && n == (s128)((u128)1 << 127))) RED(rva, "#DE in idiv");
    if (n == (s64)lo && !((s64)lo == INT64_MIN && d == -1)) { *rem = (s64)lo % d; return (s64)lo / d; }
    s128 q = n / d;
    if (q != (s64)q) RED(rva, "#DE in idiv");
    *rem = (s64)(n % d);
    return (s64)q;
}

// ---- landing points (stage 6.4). A call in a try range is wrapped in W3_TRY: the landing is
// named by the x86 rsp of the frame, kept in a list per thread, and RtlUnwindEx (runtime/except.c)
// longjmps to it with the continuation in c->rip and the registers of the frame in c.
typedef struct W3Land { struct W3Land *prev; u64 sp; jmp_buf jb; } W3Land;
extern _Thread_local W3Land *w3_land;
#define W3_TRY(l, sp_) W3Land l; l.prev = w3_land; l.sp = (sp_); w3_land = &l; \
    if (_setjmp(l.jb) && (w3_land = l.prev, 1))
#define W3_UNTRY(l) w3_land = l.prev;

// ---- strings. The direction flag is always clear: the program has no std.
// Fast string operations do not order the stores inside one block, so a plain bulk copy is allowed.
// x86 copies forward. When the destination is above the source and the ranges overlap, that
// replicates the pattern, which memmove would not.
static inline int w3_rep_bulk_ok(u64 si, u64 di, u64 bytes) {
    return di <= si || di - si >= bytes;
}
#define REP_STOS(w) { \
    u64 n_ = G(cx); \
    FENCE(); \
    if ((w) == 8) { if (n_) memset((void *)G(di), (int)(u8)G(ax), (size_t)n_); G(di) += n_; } \
    else for (; n_; n_--, G(di) += (w) / 8) Q##w(G(di), (u##w)G(ax)); \
    G(cx) = 0; \
    FENCE(); \
}
#define REP_MOVS(w) { \
    u64 n_ = G(cx), es_ = (w) / 8, b_ = n_ * es_; \
    FENCE(); \
    if (n_ && b_ / es_ == n_ && w3_rep_bulk_ok(G(si), G(di), b_)) { \
        memmove((void *)G(di), (const void *)G(si), (size_t)b_); \
        G(si) += b_; G(di) += b_; \
    } else \
        for (; n_; n_--, G(si) += es_, G(di) += es_) Q##w(G(di), P##w(G(si))); \
    G(cx) = 0; \
    FENCE(); \
}

// ---- scalar and packed floating point
#define F4(v) ((float32x4_t)(v))
#define D2(v) ((float64x2_t)(v))
#define B16(v) ((uint8x16_t)(v))
#define H8(v) ((uint16x8_t)(v))
#define SH8(v) ((int16x8_t)(v))
#define W4(v) ((uint32x4_t)(v))
#define SW4(v) ((int32x4_t)(v))
#define Q2(v) ((uint64x2_t)(v))
#define VZERO ((V)vdupq_n_u32(0))
static inline V setf32(V v, f32 f) { float32x4_t t = F4(v); t[0] = f; return (V)t; }
static inline V setf64(V v, f64 f) { float64x2_t t = D2(v); t[0] = f; return (V)t; }
static inline V setu32(V v, int i, u32 x) { v[i & 3] = x; return v; }
static inline V setu64(V v, int i, u64 x) { uint64x2_t t = Q2(v); t[i & 1] = x; return (V)t; }
static inline V setu16(V v, int i, u16 x) { uint16x8_t t = H8(v); t[i & 7] = x; return (V)t; }
static inline V setu8(V v, int i, u8 x) { uint8x16_t t = B16(v); t[i & 15] = x; return (V)t; }
// minss and maxss return the second operand when one is NaN or both are zero
#define MIN_(a, b) ((a) < (b) ? (a) : (b))
#define MAX_(a, b) ((a) > (b) ? (a) : (b))
static inline f32 minf32(f32 a, f32 b) { return MIN_(a, b); }
static inline f32 maxf32(f32 a, f32 b) { return MAX_(a, b); }
static inline f64 minf64(f64 a, f64 b) { return MIN_(a, b); }
static inline f64 maxf64(f64 a, f64 b) { return MAX_(a, b); }
static inline V minps(V a, V b) { return vbslq_u32(vcltq_f32(F4(a), F4(b)), a, b); }
static inline V maxps(V a, V b) { return vbslq_u32(vcgtq_f32(F4(a), F4(b)), a, b); }
// out of range and NaN give the "integer indefinite" value, not saturation
static inline u32 cvt32(f64 v) { return v > -2147483649.0 && v < 2147483648.0 ? (u32)(s32)v : 0x80000000u; }
static inline u64 cvt64(f64 v) { return v >= -9223372036854775808.0 && v < 9223372036854775808.0 ? (u64)(s64)v : 1ull << 63; }
static inline V cvtps(float32x4_t v) {  // v is already rounded
    uint32x4_t ok = vandq_u32(vcgeq_f32(v, vdupq_n_f32(-2147483648.0f)), vcltq_f32(v, vdupq_n_f32(2147483648.0f)));
    return vbslq_u32(ok, (V)vcvtq_s32_f32(v), vdupq_n_u32(0x80000000u));
}
static inline V cvtpd(float64x2_t v) { V r = VZERO; r[0] = cvt32(v[0]); r[1] = cvt32(v[1]); return r; }
static inline V pd2ps(float64x2_t v) { return (V)vcombine_f32(vcvt_f32_f64(v), vdup_n_f32(0)); }
static inline V dq2pd(V v) { return (V)vcvtq_f64_s64(vmovl_s32(vget_low_s32(SW4(v)))); }
static inline u32 movmskps(V v) { V t = vshrq_n_u32(v, 31); return t[0] | t[1] << 1 | t[2] << 2 | t[3] << 3; }
static inline u32 movmskpd(V v) { return (u32)(Q2(v)[0] >> 63 | Q2(v)[1] >> 63 << 1); }
static inline u32 movmskb(V v) {
    static const s8 sh[16] = {-7, -6, -5, -4, -3, -2, -1, 0, -7, -6, -5, -4, -3, -2, -1, 0};
    uint8x16_t t = vshlq_u8(vandq_u8(B16(v), vdupq_n_u8(0x80)), vld1q_s8(sh));
    return vaddv_u8(vget_low_u8(t)) | (u32)vaddv_u8(vget_high_u8(t)) << 8;
}
static inline V pshufb(V a, V m) { return (V)vqtbl1q_u8(B16(a), vandq_u8(B16(m), vdupq_n_u8(0x8F))); }
static inline V pmaddwd(V a, V b) {
    return (V)vpaddq_s32(vmull_s16(vget_low_s16(SH8(a)), vget_low_s16(SH8(b))), vmull_high_s16(SH8(a), SH8(b)));
}
static inline V pmulhw(V a, V b) {
    return (V)vuzp2q_s16(SH8(vmull_s16(vget_low_s16(SH8(a)), vget_low_s16(SH8(b)))), SH8(vmull_high_s16(SH8(a), SH8(b))));
}
static inline V shlq(V v, u64 n) { return n > 63 ? VZERO : (V)vshlq_u64(Q2(v), vdupq_n_s64((s64)n)); }
static inline V shrq(V v, u64 n) { return n > 63 ? VZERO : (V)vshlq_u64(Q2(v), vdupq_n_s64(-(s64)n)); }
static inline V shld(V v, u64 n) { return n > 31 ? VZERO : vshlq_u32(v, vdupq_n_s32((s32)n)); }
static inline V shrd(V v, u64 n) { return n > 31 ? VZERO : vshlq_u32(v, vdupq_n_s32(-(s32)n)); }
static inline V sard(V v, u64 n) { return (V)vshlq_s32(SW4(v), vdupq_n_s32(n > 31 ? -31 : -(s32)n)); }
static inline V sarw(V v, u64 n) { return (V)vshlq_s16(SH8(v), vdupq_n_s16(n > 15 ? -15 : -(s16)n)); }
static inline V addsub(V a, V b, u32 even, u32 odd) {  // sign masks for b
    const V m = {even, odd, even, odd};
    return (V)vaddq_f32(F4(a), F4(veorq_u32(b, m)));
}
static inline V fma4(float32x4_t a, float32x4_t b, float32x4_t z) { return (V)vfmaq_f32(z, a, b); }
// rcpps and rsqrtps are approximations whose bits differ between CPUs. These are exact, but like on
// x86 they take denormals for zeros and never return one.
static inline V nodenorm(V v) { return vbslq_u32(vtstq_u32(v, vdupq_n_u32(0x7F800000)), v, v & vdupq_n_u32(0x80000000u)); }
static inline V rcpps(V v) { return nodenorm((V)(vdupq_n_f32(1.0f) / F4(nodenorm(v)))); }
static inline V rsqrtps(V v) {  // the root of -0 is -0, so -0 gives minus infinity
    return (V)(vdupq_n_f32(1.0f) / vsqrtq_f32(F4(nodenorm(v))));
}
#define RCP(x) (F4(rcpps((V)vdupq_n_f32(x)))[0])
static inline V insertps(V a, V b, u32 imm) {
    a[imm >> 4 & 3] = b[imm >> 6 & 3];
    for (int i = 0; i < 4; i++) if (imm >> i & 1) a[i] = 0;
    return a;
}

typedef struct { u32 cx; u8 cf, zf, sf, of; } Pcmpistri;
// pcmpestri (explicit): the lengths are eax and edx; pcmpistri: each string ends at its first zero
static inline Pcmpistri pcmpxstri(V a, V b, u32 imm, int explicit_, s64 ea, s64 ed) {
    int n = imm & 1 ? 8 : 16, la = n, lb = n;
    s32 p[16], q[16];
    for (int i = 0; i < n; i++) {
        p[i] = n == 8 ? imm & 2 ? (s16)H8(a)[i] : H8(a)[i] : imm & 2 ? (s8)B16(a)[i] : B16(a)[i];
        q[i] = n == 8 ? imm & 2 ? (s16)H8(b)[i] : H8(b)[i] : imm & 2 ? (s8)B16(b)[i] : B16(b)[i];
    }
    if (!explicit_)
        for (int i = n - 1; i >= 0; i--) { if (!p[i]) la = i; if (!q[i]) lb = i; }
    else {
        s64 x = ea < 0 ? -ea : ea, y = ed < 0 ? -ed : ed;   // the absolute value, saturated to n
        la = x > n ? n : (int)x; lb = y > n ? n : (int)y;
    }
    u32 r = 0, all = (1u << n) - 1;
    for (int j = 0; j < n; j++) {
        int hit = 0;
        switch (imm >> 2 & 3) {
        case 0: for (int i = 0; i < la; i++) hit |= j < lb && p[i] == q[j]; break;
        case 1: for (int i = 0; i + 1 < la; i += 2) hit |= j < lb && p[i] <= q[j] && q[j] <= p[i + 1]; break;
        case 2: hit = j < la && j < lb ? p[j] == q[j] : j >= la && j >= lb; break;
        case 3: hit = 1; for (int i = 0; i + j < n && i < la; i++) hit &= i + j < lb && p[i] == q[i + j]; break;
        }
        r |= (u32)hit << j;
    }
    if (imm & 0x10) r ^= imm & 0x20 ? (1u << lb) - 1 : all;
    Pcmpistri o = {r ? imm & 0x40 ? 31 - (u32)__builtin_clz(r) : (u32)__builtin_ctz(r) : (u32)n, r != 0, lb < n, la < n, (u8)(r & 1)};
    return o;
}
static inline Pcmpistri pcmpistri(V a, V b, u32 imm) { return pcmpxstri(a, b, imm, 0, 0, 0); }

// ---- forms of W3 PC 5.01
// pmovzx with a 64-bit (q) result: element e of the source, from bits of width f, part p of the result
static inline V zxq(V v, int f, int p) {
    uint64x2_t r;
    for (int i = 0; i < 2; i++) {
        int e = 2 * p + i;
        r[i] = f == 8 ? B16(v)[e] : f == 16 ? H8(v)[e] : v[e];
    }
    return (V)r;
}
// pmovsx to qwords: the same, sign-extended
static inline V sxq(V v, int f, int p) {
    int64x2_t r;
    for (int i = 0; i < 2; i++) {
        int e = 2 * p + i;
        r[i] = f == 8 ? (s8)B16(v)[e] : f == 16 ? (s16)H8(v)[e] : (s32)v[e];
    }
    return (V)r;
}
// dpps: the products the high nibble picks, summed as (0+1)+(2+3), into the lanes the low nibble picks
static inline V dpps(V a, V b, u32 imm) {
    float32x4_t x = F4(a), y = F4(b), p;
    for (int i = 0; i < 4; i++) p[i] = imm >> (4 + i) & 1 ? x[i] * y[i] : 0.0f;
    f32 s = (p[0] + p[1]) + (p[2] + p[3]);
    float32x4_t r;
    for (int i = 0; i < 4; i++) r[i] = imm >> i & 1 ? s : 0.0f;
    return (V)r;
}
// variable shifts: a count past the width gives 0 (sravd: the sign)
static inline V sllvd(V a, V n) { V r; for (int i = 0; i < 4; i++) r[i] = n[i] > 31 ? 0 : a[i] << n[i]; return r; }
static inline V srlvd(V a, V n) { V r; for (int i = 0; i < 4; i++) r[i] = n[i] > 31 ? 0 : a[i] >> n[i]; return r; }
static inline V sravd(V a, V n) { V r; for (int i = 0; i < 4; i++) r[i] = (u32)((s32)a[i] >> (n[i] > 31 ? 31 : n[i])); return r; }
static inline V sllvq(V a, V n) {
    uint64x2_t x = Q2(a), c = Q2(n), r; for (int i = 0; i < 2; i++) r[i] = c[i] > 63 ? 0 : x[i] << c[i]; return (V)r;
}
static inline V srlvq(V a, V n) {
    uint64x2_t x = Q2(a), c = Q2(n), r; for (int i = 0; i < 2; i++) r[i] = c[i] > 63 ? 0 : x[i] >> c[i]; return (V)r;
}
static inline V perm2f128(V a0, V a1, V b0, V b1, u32 c) {
    V s[4] = {a0, a1, b0, b1};
    return c & 8 ? VZERO : s[c & 3];
}
// cvtps2ph: imm bit 2 takes the rounding of MXCSR (the FPCR the runtime keeps in step), else imm
// bits 1-0 choose it for this one conversion: 0 nearest-even, 1 down, 2 up, 3 toward zero
static inline V cvtps2ph(V lo, V hi, u32 imm) {
    u64 old, mode = (u64[]){0, 2, 1, 3}[imm & 3];
    __asm__ volatile("mrs %0, fpcr" : "=r"(old));
    if (!(imm & 4)) __asm__ volatile("msr fpcr, %0" :: "r"((old & ~(3ull << 22)) | mode << 22));
    V r = (V)vcombine_f16(vcvt_f16_f32(F4(lo)), vcvt_f16_f32(F4(hi)));
    if (!(imm & 4)) __asm__ volatile("msr fpcr, %0" :: "r"(old));
    return r;
}
static inline u64 rdtsc_(void) { u64 t; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); return t; }
#endif

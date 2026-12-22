/**
 * Manual function overrides and ICALL diagnostics
 *
 * This file provides:
 *   - recomp_lookup_manual()  : intercept specific Xbox VAs with hand-written code
 *   - recomp_icall_fail_log() : log when an indirect call target can't be resolved
 *   - ICALL trace ring buffer  : globals used by the RECOMP_ICALL macro
 *
 * The recomp pipeline generates an auto-dispatch table (recomp_lookup) that
 * resolves most function addresses. recomp_lookup_manual() is called FIRST,
 * giving you a chance to override any function with a custom implementation.
 *
 * Common reasons to add manual overrides:
 *   - Trace a function to understand call flow (wrap the generated version)
 *   - Fix a function the lifter translated incorrectly
 *   - Stub out a function that crashes (return early, set eax to a safe value)
 *   - Redirect a function to a native implementation (e.g., skip CRT init)
 *   - Intercept D3D/audio calls for custom rendering or sound
 */

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>   /* ptrdiff_t: not in stdlib.h off MSVC */
#include <stdlib.h>   /* getenv, exit: the spin verdict below */
#include <string.h>   /* strcmp: RECOMP_ICALL_FATAL */
#include <math.h>     /* floor */

/* One diagnostic report, one piece.
 *
 * Each report below is a dozen fprintf calls and the CRT takes its lock per
 * call, so with more than one guest thread running the lines interleave in
 * the middle of a report. Dino Crisis 3 runs six workers once it is past its
 * menus, and its log came out like this:
 *
 *   callers: 0x004DB424 <- 0x002705B4 <- 0x002705B4[ICALL] unresolved jump
 *   target 0x41B0B870 -- 1 time(s) (total calls: 6930990)
 *
 * -- two threads' reports spliced together, with a caller list that stops
 * mid-sentence and an address that belongs to neither line as read. These
 * diagnostics exist to be read during exactly the multi-threaded bring-up
 * that breaks them.
 *
 * The CRT exposes the lock these calls were already taking one at a time, so
 * hold it across the whole report instead. */
#if defined(_MSC_VER)
#  define RECOMP_DIAG_LOCK()   _lock_file(stderr)
#  define RECOMP_DIAG_UNLOCK() _unlock_file(stderr)
#elif defined(__unix__) || defined(__APPLE__)
#  define RECOMP_DIAG_LOCK()   flockfile(stderr)
#  define RECOMP_DIAG_UNLOCK() funlockfile(stderr)
#else
#  define RECOMP_DIAG_LOCK()   ((void)0)
#  define RECOMP_DIAG_UNLOCK() ((void)0)
#endif

/* ── ICALL trace ring buffer ───────────────────────────────── */

/*
 * These globals are written by the RECOMP_ICALL macro (defined in
 * recomp_types.h) every time an indirect call is dispatched. When a
 * crash occurs, the VEH handler or recomp_icall_fail_log() can dump
 * the last 16 call targets to help you trace what happened.
 *
 * The runtime owns them: xbox_kernel defines all three in
 * src/kernel/xbox_memory_layout.c, and recomp_types.h declares them extern.
 * Declare, do not define -- a definition here as well is a duplicate symbol,
 * and a project copied from this template failed to link on all three:
 *
 *   xbox_memory_layout.obj : error LNK2005: g_icall_count already defined
 *                            in recomp_manual.obj
 */
extern volatile uint32_t g_icall_trace[16];
extern volatile uint32_t g_icall_trace_idx;
extern volatile uint64_t g_icall_count;

typedef void (*recomp_func_t)(void);

/* ── Register state (defined in xbox_memory_layout.c) ──────── */

/* The guest registers (g_eax, g_esp, g_icall_saved_esp, ...) are fields of
 * one thread-local struct, declared once in recomp_cpu.h, which the lifter
 * copies into gen/ beside the code it describes. Take them from there; never
 * redeclare one here. They used to be redeclared by hand, and a declaration
 * without the thread-local storage class linked and silently read other
 * storage, so every read got 0 -- which is why the log below once reported
 * no call site: not because the guest esp was stale, but because this file
 * was not reading the guest esp at all. The names are macros now, so a
 * redeclaration no longer compiles. */
#include "recomp/gen/recomp_cpu.h"

/* g_eax: recomp_cpu.h. */
/* The guest stack pointer. At the moment an indirect call is refused, the
 * caller has already pushed its guest return address, so the top of the
 * guest stack is the call site -- the one thing the old log did not say. */
/* g_esp: recomp_cpu.h. */
extern ptrdiff_t g_xbox_mem_offset;
/* The lifted code sections, so a value on the guest stack can be told
 * apart from data when naming the callers of a refused call. */
extern uint32_t g_xbox_code_lo;
extern uint32_t g_xbox_code_hi;
/* The esp the dispatch macro captured. Not g_esp, which is stale by the time
 * a refused call is reported. Zero when the title's generated header predates
 * this, and the log then says it has no callers rather than inventing them. */
/* g_icall_saved_esp: recomp_cpu.h. */
/* Which dispatch form was refused: 0 unknown, 1 call, 2 jump. Unknown
 * means this title was lifted before the macros published it. */
/* g_icall_dispatch_form: recomp_cpu.h. */

/* ── Manual function overrides ─────────────────────────────── */

/*
 * Return a function pointer to override the given Xbox VA, or NULL
 * to fall through to the auto-generated dispatch table.
 *
 * This is called on every indirect call (RECOMP_ICALL) and every
 * direct call through the dispatch table, so keep it fast. A chain
 * of if-statements on uint32_t compiles to a simple comparison
 * sequence; for large override tables, consider a sorted array
 * with binary search.
 *
 * Examples of common override patterns:
 *
 *   // Trace wrapper: log entry/exit around the generated function
 *   extern void sub_00012345(void);
 *   static void traced_sub_00012345(void) {
 *       fprintf(stderr, "[TRACE] sub_00012345 entered, eax=0x%08X\n", g_eax);
 *       sub_00012345();
 *       fprintf(stderr, "[TRACE] sub_00012345 returned, eax=0x%08X\n", g_eax);
 *   }
 *
 *   // Stub: skip a function entirely (return 0 in eax)
 *   static void stub_00067890(void) {
 *       g_eax = 0;
 *   }
 *
 *   // Fix: replace a broken lifted function with correct C
 *   static void fixed_sub_000ABCDE(void) {
 *       // Read arguments from stack/registers per calling convention
 *       uint32_t arg1 = g_ecx;
 *       uint32_t arg2 = MEM32(g_esp + 4);
 *       // ... correct implementation ...
 *       g_eax = result;
 *   }
 */
recomp_func_t recomp_lookup_manual(uint32_t xbox_va)
{
    /*
     * TODO: Add your overrides here. Examples:
     *
     * if (xbox_va == 0x00012345) return traced_sub_00012345;
     * if (xbox_va == 0x00067890) return stub_00067890;
     * if (xbox_va == 0x000ABCDE) return fixed_sub_000ABCDE;
     */

    (void)xbox_va;
    return (recomp_func_t)0;
}

/* ── ICALL failure logging ─────────────────────────────────── */

/*
 * Called when RECOMP_ICALL cannot resolve a target address.
 * This usually means one of:
 *   - A vtable dispatch to an address not in the dispatch table
 *   - A function pointer loaded from uninitialized or corrupt memory
 *   - A kernel thunk address that the bridge doesn't handle
 *
 * During early bring-up you will see many of these. Most are harmless
 * (the ICALL macro pops the dummy return address and continues).
 * Focus on the ones that cause crashes or incorrect behavior.
 */
void recomp_icall_fail_log(uint32_t va)
{
    /*
     * Rate-limited per target, reporting at 1, 10, 100 ...
     *
     * An unresolved target inside a loop is the normal case, not the rare
     * one: Mortal Kombat: Deadly Alliance produced 46843 of these for a
     * single address in one 30-second run, seventeen lines each. That buries
     * every other diagnostic in the log and says nothing the first report did
     * not. The progression is the useful part -- one line says a target was
     * never identified, a run of them says the title is stuck on it.
     */
    enum { SLOTS = 16 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }

    RECOMP_DIAG_LOCK();
    fprintf(stderr, "[ICALL] unresolved %starget 0x%08X -- %llu time(s) "
                    "(total calls: %llu)\n",
            g_icall_dispatch_form == 1 ? "call " :
            g_icall_dispatch_form == 2 ? "jump " : "",
            va, (unsigned long long)hits[i],
            (unsigned long long)g_icall_count);
    if (g_icall_dispatch_form == 2 && hits[i] == 1)
        fprintf(stderr, "  a jump, not a call: if this address is inside a "
                        "function rather than at its start, the guest is doing "
                        "its own control flow (a coroutine, a longjmp, or a "
                        "switch arm) and seeding it as a function will not "
                        "help\n");

    /*
     * Who called it. The lifted caller pushed its return address on the guest
     * stack, so code-range values above esp name the chain -- the same scan
     * the memory watchpoints use. It is a heuristic: stale return addresses
     * from earlier frames show up too, and the first entry is the reliable
     * one. It is still the difference between an address with no context and
     * a function to open, which is what an unresolved target needs.
     */
    {
        const uint8_t *stack = (const uint8_t *)g_xbox_mem_offset
                             + g_icall_saved_esp;
        int shown = 0;
        fprintf(stderr, "  callers:");
        for (i = 0; g_xbox_mem_offset && g_icall_saved_esp
                    && i < 160 && shown < 6; i++) {
            uint32_t v;
            memcpy(&v, stack + (size_t)i * 4, sizeof v);
            if (v >= g_xbox_code_lo && v < g_xbox_code_hi) {
                fprintf(stderr, "%s 0x%08X", shown ? " <-" : "", v);
                shown++;
            }
        }
        if (!shown)
            fprintf(stderr, " (none on the stack)");
        fprintf(stderr, "\n");
    }

    /* The recent-target ring buffer, once per address. What ran just before
     * an unresolved call is context for the first report and noise after. */
    if (hits[i] == 1) {
        fprintf(stderr, "  Recent ICALL targets:\n");
        for (i = 0; i < 16; i++) {
            int idx = (g_icall_trace_idx - 16 + i) & 15;
            if (g_icall_trace[idx])
                fprintf(stderr, "    [%2d] 0x%08X\n", i, g_icall_trace[idx]);
        }
    }
    RECOMP_DIAG_UNLOCK();
    fflush(stderr);
}
/* An indirect call whose target is not code: a null or wild function pointer.
 *
 * Skipping these is right -- calling a data address is worse -- but skipping
 * them *silently* is not. They almost always arrive inside a loop, so the
 * symptom is a hang with no output rather than a diagnosable null vtable call.
 *
 * Rate-limited per address: a spin can produce millions of these, and the
 * useful information is which addresses occur, not how often.
 */
void recomp_icall_not_code_log(uint32_t va, uint32_t saved_esp)
{
    /* A power of ten, because the rate limiter above only reaches this
     * function body at 1, 10, 100 ... and the verdict has to land on one of
     * those. A hundred thousand skips of one target is unambiguous: no title
     * makes progress through that. */
    enum { SLOTS = 16, SPIN_VERDICT = 100000 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    static int said_it;   /* the verdict below is said once, not once per target */
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    /* Report at 1, 10, 100, 1000 ... rather than once. A single line says a
     * wild pointer was skipped; the progression says it is being skipped in a
     * loop, which is the difference between a curiosity and the reason the
     * title is hung. */
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }
    {
        /* The call site, read off the guest stack. Without it the log
         * says a wild pointer was skipped but not by whom, and the
         * caller is the only thing that leads anywhere.
         *
         * It comes from the esp the dispatch macro captured, not from
         * g_esp. The lifted call site pushes its return address onto the
         * *local* esp and only syncs g_esp at certain points, so g_esp is
         * stale here -- it read 0 exactly when a null target most needed
         * explaining, which sent three rounds of Jet Set Radio Future
         * chasing inferences instead of a call site. saved_esp is the value
         * before that push, so the return address is the dword below it.
         *
         * Only for the call form. A tail jump pushes no return address, so
         * that dword is whatever the frame happened to leave there: Tony
         * Hawk's Pro Skater 2X reported "from 0x00000008" and then "from
         * 0x00000004" for the same million skipped calls, and both are
         * plainly not code. Printing a number that cannot be an address as
         * though it were the caller is worse than printing nothing, because
         * it is the one field a reader goes to next.
         *
         * So: name the form, and where the top of the stack cannot answer,
         * scan for code-range values the way the unresolved-target logger
         * above does. Stale return addresses from earlier frames come back
         * too and the first is the reliable one, but a list of real code
         * addresses is a place to start and 0x00000008 is not. */
        uint32_t caller = 0;
        if (g_icall_dispatch_form != 2 && saved_esp >= 4 && g_xbox_mem_offset)
            caller = *(const uint32_t *)((const uint8_t *)g_xbox_mem_offset
                                         + (saved_esp - 4));
        if (caller < g_xbox_code_lo || caller >= g_xbox_code_hi)
            caller = 0;
        RECOMP_DIAG_LOCK();
    fprintf(stderr, "[ICALL] target 0x%08X is not code -- skipped "
                        "%llu time(s) via a %s",
                va, (unsigned long long)hits[i],
                g_icall_dispatch_form == 2 ? "jump" : "call");
        if (caller)
            fprintf(stderr, " from 0x%08X", caller);
        fprintf(stderr, " (null or wild function pointer, at call #%llu)\n",
                (unsigned long long)g_icall_count);

        /* The stack scan, once per address: the same heuristic the
         * unresolved-target logger uses, and the only thing that names a
         * caller when the return address is not where it should be. */
        if (hits[i] == 1) {
            const uint8_t *stack = (const uint8_t *)g_xbox_mem_offset
                                 + saved_esp;
            int shown = 0, k;
            fprintf(stderr, "  callers:");
            for (k = 0; g_xbox_mem_offset && saved_esp
                        && k < 160 && shown < 6; k++) {
                uint32_t v;
                memcpy(&v, stack + (size_t)k * 4, sizeof v);
                if (v >= g_xbox_code_lo && v < g_xbox_code_hi) {
                    fprintf(stderr, "%s 0x%08X", shown ? " <-" : "", v);
                    shown++;
                }
            }
            if (!shown)
                fprintf(stderr, " (none on the stack)");
            fprintf(stderr, "\n");
        }

        /* RECOMP_ICALL_FATAL=1: fault here instead of skipping, so the crash
         * handler prints the guest call stack that reached this call.
         *
         * The caller printed above is read from the top of the guest stack,
         * which is right only when the lifted call site pushed a return
         * address there and nothing has since moved esp. When it reads 0 --
         * exactly the case where a null target most needs explaining -- the
         * line says a wild pointer was skipped and nothing about by whom. A
         * deliberate fault costs the run and buys the backtrace. */
        {
            static int fatal = -1;
            if (fatal < 0) {
                const char *v = getenv("RECOMP_ICALL_FATAL");
                fatal = v && *v && strcmp(v, "0") != 0;
            }
            if (fatal) {
                fprintf(stderr, "[ICALL] RECOMP_ICALL_FATAL: faulting here for "
                                "a backtrace\n");
                fflush(stderr);
                *(volatile int *)0 = 1;
            }
        }
    }

    /* Past a certain count this stops being a warning and becomes a verdict.
     *
     * A skipped call sets eax to 0 and returns. Zero is a fine answer for a
     * null function pointer in most code -- it reads as NULL, false, or
     * nothing -- but it is also S_OK, so in COM-shaped code a loop that
     * repeats while the result is non-negative can never leave. Panzer
     * Dragoon Orta hung exactly there, three billion skips in forty seconds,
     * with no frame ever presented.
     *
     * The value is deliberately left alone: there is no return value that is
     * right for both conventions, and guessing failure would break the
     * callers for which zero is correct. What can be fixed is the silence.
     * Say plainly that the title is hung, once, and say what to do about it.
     */
    if (hits[i] == SPIN_VERDICT && !said_it) {
        said_it = 1;
        fprintf(stderr,
            "[ICALL] ^^ this is a hang, not slow progress. One target has been\n"
            "        skipped %d times. The skip returns eax = 0, which is also\n"
            "        S_OK, so a loop testing for a non-negative result will\n"
            "        never exit. Try `py -3 -m tools.seed_from_log <log>` to\n"
            "        recover the target as a function, and read\n"
            "        docs/technical/memory-watchpoints.md for who wrote the\n"
            "        pointer. Set RECOMP_ICALL_SPIN_FATAL=1 to stop here\n"
            "        instead of spinning.\n", SPIN_VERDICT);
        fflush(stderr);
        if (getenv("RECOMP_ICALL_SPIN_FATAL")) {
            fprintf(stderr, "[ICALL] RECOMP_ICALL_SPIN_FATAL is set; exiting.\n");
            fflush(stderr);
            exit(3);
        }
    }
    RECOMP_DIAG_UNLOCK();
    fflush(stderr);
}

#define XB32(va) (*(volatile uint32_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

/* ── Movie pictures to the screen, natively (xmv_native.c) ───────────────
 *
 * sub_001731C3 (stdcall, 9 arguments, ret 0x24) converts a decoded XMV
 * picture's YUV 4:2:0 macroblocks into the movie's A8R8G8B8 surface.
 * xmv_native.c does the same arithmetic in native SSE. RECOMP_XMV_NATIVE=0
 * runs the lifted one; RECOMP_XMV_CHECK=1 runs both and compares every
 * pixel (the native result into a buffer, the lifted one into the surface,
 * which keeps the lifted picture). */
/* The decoder's hot leaves (IDCT, loop filters, ...): the lifted code with
 * its registers kept in locals, made at build time by scripts/gen_xmv_fast.py
 * (see there). RECOMP_XMV_FAST=0 runs the lifted functions as generated. */
static int xmv_fast_on(void)
{
    static int on = -1;
    if (on < 0) {
#ifdef DDR_HAVE_XMV_FAST
        const char *v = getenv("RECOMP_XMV_FAST");
        on = !(v && !strcmp(v, "0"));
#else
        on = 0;
#endif
        fprintf(stderr, "[XMV] decoder leaves: %s\n", on ? "register-cached copies" : "lifted");
        fflush(stderr);
    }
    return on;
}

/* Spelled out for the lifter, which finds a wrap by this line: */
extern void sub_00175327_gen(void);
extern void sub_00176033_gen(void);
extern void sub_00176201_gen(void);
extern void sub_00176E01_gen(void);
extern void sub_00176C02_gen(void);
extern void sub_00175FAE_gen(void);

#ifdef DDR_HAVE_XMV_FAST
#define XMV_FAST(addr)                                                  \
    extern void sub_##addr##_gen(void);                                   \
    void sub_##addr##_fast(void);                                         \
    void sub_##addr(void)                                                 \
    {                                                                     \
        if (xmv_fast_on()) sub_##addr##_fast(); else sub_##addr##_gen();  \
    }
#else
#define XMV_FAST(addr)                                                    \
    extern void sub_##addr##_gen(void);                                   \
    void sub_##addr(void) { (void)xmv_fast_on(); sub_##addr##_gen(); }
#endif
XMV_FAST(00175327)
XMV_FAST(00176033)
XMV_FAST(00176201)
XMV_FAST(00176E01)
XMV_FAST(00176C02)
XMV_FAST(00175FAE)

extern void sub_001731C3_gen(void);
void ddr_xmv_argb(uint32_t mbx, uint32_t mby, const uint8_t *y, const uint8_t *u,
                  const uint8_t *v, uint32_t width, uint32_t height, uint8_t *dst,
                  uint32_t pitch);

#define XMV_HOST(va) ((uint8_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

void sub_001731C3(void)
{
    static int native = -1, check = -1;
    static unsigned long calls, bad_calls, bad_pixels;
    uint32_t a[9], i;

    if (native < 0) {
        const char *v = getenv("RECOMP_XMV_NATIVE");
        const char *c = getenv("RECOMP_XMV_CHECK");
        native = !(v && !strcmp(v, "0"));
        check = c && *c && strcmp(c, "0") != 0;
        fprintf(stderr, "[XMV] picture conversion: %s%s\n", native ? "native" : "lifted",
                check ? " (checked against the lifted one)" : "");
        fflush(stderr);
    }
    for (i = 0; i < 9; i++)
        a[i] = XB32(g_esp + 4u + 4u * i);
    /* RECOMP_XMV_HASH=1: an FNV hash of each decoded picture's planes, to
     * compare the decoder's output between two runs (RECOMP_XMV_FAST=0/1). */
    {
        static int hash = -1;
        static unsigned long pics;
        if (hash < 0) {
            const char *h = getenv("RECOMP_XMV_HASH");
            hash = h && *h && strcmp(h, "0") != 0;
        }
        if (hash) {
            uint32_t ysz = a[0] * 16u * a[1] * 16u, k, fnv = 2166136261u;
            const uint8_t *py = XMV_HOST(a[2]), *pu = XMV_HOST(a[3]), *pv = XMV_HOST(a[4]);
            for (k = 0; k < ysz; k++) { fnv ^= py[k]; fnv *= 16777619u; }
            for (k = 0; k < ysz / 4u; k++) { fnv ^= pu[k]; fnv *= 16777619u; fnv ^= pv[k]; fnv *= 16777619u; }
            fprintf(stderr, "[XMV] pic %lu %08X\n", ++pics, fnv);
        }
    }
    if (!native) {
        sub_001731C3_gen();
        return;
    }
    if (check) {
        uint32_t w = a[5], h = a[6], pitch = a[8], r, c;
        uint8_t *mine = (uint8_t *)malloc((size_t)pitch * h);
        unsigned long bad = 0;

        if (!mine) {
            sub_001731C3_gen();
            return;
        }
        ddr_xmv_argb(a[0], a[1], XMV_HOST(a[2]), XMV_HOST(a[3]), XMV_HOST(a[4]),
                     w, h, mine, pitch);
        sub_001731C3_gen();                       /* the lifted one, into the surface */
        for (r = 0; r < h; r++)
            for (c = 0; c < w; c++) {
                uint32_t p0, p1;
                memcpy(&p0, mine + r * pitch + c * 4, 4);
                memcpy(&p1, XMV_HOST(a[7]) + r * pitch + c * 4, 4);
                if (p0 != p1) {
                    if (bad_pixels + bad < 8)
                        fprintf(stderr, "[XMV] check: pixel (%u,%u) native %08X lifted %08X\n",
                                c, r, p0, p1);
                    bad++;
                }
            }
        free(mine);
        calls++;
        if (bad) {
            bad_calls++;
            bad_pixels += bad;
        }
        if (calls % 200 == 1 || bad)
            fprintf(stderr, "[XMV] check: %lu pictures (%ux%u), %lu with differences, %lu pixels differ\n",
                    calls, w, h, bad_calls, bad_pixels);
        return;
    }
    ddr_xmv_argb(a[0], a[1], XMV_HOST(a[2]), XMV_HOST(a[3]), XMV_HOST(a[4]),
                 a[5], a[6], XMV_HOST(a[7]), a[8]);
    g_esp += 4u + 0x24u;                          /* its ret 0x24 */
}

#define XB16(va) (*(volatile uint16_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define XB8(va)  (*(volatile int8_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define XBF(va)  (*(volatile float *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

/* ── The play screen's data, as the hooks below use it ───────────────────
 *
 * Play object (ecx of every function here; also at [0x0028BDC4]):
 *   +0x1C            tempo table: +0 count, +8 -> beats, +0x18 -> ticks
 *   +0x64            song clock: +0 tick (1/150 s), +4 last frame's tick,
 *                    +8 beat position (1,024 a beat), +0xC last frame's
 *   +0x7C            the same for all players together
 *   +0x94 + 0x18*p   the same for player p
 *   +0xF4 + 0x8C*p   input: u16 held, pressed < 40.7 ms ago, held < 267 ms
 *                    ago, newly pressed; +0xC and +0x4C: per arrow, when it
 *                    was last held and last pressed (float, s)
 *   +0x328 + 0xB0*p  the player's notes, begin and end, 28 bytes each: +0 u16
 *                    arrows, +2 u16 arrows whose freeze ends here, +4 flags
 *                    (1 freeze), +8 tick, +0xC beat, +0x10 press tick (-1
 *                    none), +0x14 / +0x18 tick / beat the freeze ended
 * Session object at [0x0029033C]: +0x2C + 0x48*p player type (0 none, 1 a
 * player here, 2 the demo's), +0x154 arrow layout (4, 8, 16 arrows). */
enum { SESSION_PTR = 0x0029033C, FRAME_MS = 0x00291644, FRAME_COUNT = 0x0029164C,
       TIMING_OFFSET = 0x0027B244, NOTE_SIZE = 0x1C, PLAYERS = 4 };

extern const char *recomp_config_lookup(const char *env_name, const char *key);

volatile int g_smooth_scroll = 1, g_instant_judge, g_exact_timing, g_fast_loading;
volatile int g_both_buttons = 1;            /* both_buttons: second_button() below */

static uint32_t player_type(uint32_t p)
{
    return XB32(XB32(SESSION_PTR) + 0x2Cu + 0x48u * p);
}

/* ── Smooth note scrolling (smooth_scroll; RECOMP_SMOOTH_SCROLL) ──────────
 *
 * sub_00032520 runs once a frame in play: the song's sample position
 * (sub_00051640) becomes a whole tick (samples * 150 / 44100, less twice the
 * timing offset), and sub_00032380 turns that into the beat position the
 * notes are drawn from, dropping its low five bits. So the arrows move in
 * steps of 1/32 of a beat, unevenly at 60 Hz.
 *
 * The original runs first and its tick is kept. Then the beat position alone
 * is worked out again from the exact sample position, without the rounding,
 * in the segment sub_00032380 picks. It never goes back (the original's own
 * rule), so the song's events, which act on what it passed since last frame,
 * each happen once.
 *
 * While no music plays, the original adds frame ms * 3 / 20 ticks and one
 * more on every other frame: right on average at 60 Hz (2.5 a frame), too
 * fast above it (at 1,000 fps, 500 a second instead of 150). There it is
 * given the whole ticks due, the remainder kept. */
extern void sub_00032520_gen(void);
extern void sub_00051640_gen(void);

static int32_t g_samples;
static int g_samples_read;
static double g_song_exact;                   /* this frame's song time, ticks */

void sub_00051640(void)
{
    uint32_t ret = XB32(g_esp);

    sub_00051640_gen();                       /* the music's sample position */
    if (ret == 0x00032549u) {                 /* asked by sub_00032520 */
        g_samples = (int32_t)g_eax;
        g_samples_read = 1;
    }
}

/* The beat position at a song time, unrounded. 0: leave the game's. */
static int beat_exact(uint32_t obj, double at, double *pos)
{
    uint32_t tab = obj + 0x1Cu, beats = XB32(tab + 8u), ticks = XB32(tab + 0x18u);
    int32_t n = (int32_t)XB32(tab), t = (int32_t)floor(at), k, last = 0, t0, t1, b0, b1;

    if (n < 2 || !beats || !ticks)
        return 0;
    if (t < (int32_t)XB32(ticks))
        k = 0;
    else {
        for (k = 0; k < n - 1; k++) {
            t0 = (int32_t)XB32(ticks + 4u * (uint32_t)k);
            t1 = (int32_t)XB32(ticks + 4u * (uint32_t)k + 4u);
            if (t1 != t0)
                last = k;
            if (t0 <= t && t < t1)
                break;
        }
        if (k >= n - 1)
            k = last;
    }
    t0 = (int32_t)XB32(ticks + 4u * (uint32_t)k);
    t1 = (int32_t)XB32(ticks + 4u * (uint32_t)k + 4u);
    b0 = (int32_t)XB32(beats + 4u * (uint32_t)k);
    b1 = (int32_t)XB32(beats + 4u * (uint32_t)k + 4u);
    if (t1 == t0)
        return 0;
    *pos = (double)b0 + (double)(b1 - b0) * (at - (double)t0) / (double)(t1 - t0);
    return 1;
}

void sub_00032520(void)
{
    static uint32_t owed;                     /* 1/20 ticks, while no music plays */
    uint32_t obj = g_ecx, ms = XB32(FRAME_MS), count = XB32(FRAME_COUNT), p, whole = 0;
    int32_t before = (int32_t)XB32(obj + 0x64u), tick, now, prev;
    int timed = ms < 1000u && (ms < 14u || g_smooth_scroll);
    double pos;

    if (timed) {
        owed += ms * 3u;
        whole = owed / 20u;
        owed %= 20u;
        XB32(FRAME_MS) = (whole * 20u + 2u) / 3u;       /* * 3 / 20 is whole again */
        XB32(FRAME_COUNT) = 0;
    }
    g_samples_read = 0;
    sub_00032520_gen();
    XB32(FRAME_MS) = ms;
    XB32(FRAME_COUNT) = count;

    tick = (int32_t)XB32(obj + 0x64u);
    if (g_samples_read)
        g_song_exact = (double)g_samples * 150.0 / 44100.0 - 2.0 * (double)XB8(TIMING_OFFSET);
    else if (timed && tick == before + (int32_t)whole)
        g_song_exact = (double)tick + (double)owed / 20.0;
    else
        g_song_exact = (double)tick;
    /* The tick is held when the music's cursor is behind it. */
    if (g_song_exact < (double)tick)
        g_song_exact = (double)tick;
    else if (g_song_exact >= (double)tick + 1.0)
        g_song_exact = (double)tick + 0.999;

    if (!g_smooth_scroll || !beat_exact(obj, g_song_exact, &pos))
        return;
    prev = (int32_t)XB32(obj + 0x70u);
    now = (int32_t)floor(pos + 0.5);
    if (now < prev)
        now = prev;
    XB32(obj + 0x6Cu) = (uint32_t)now;
    for (p = 0; p < PLAYERS; p++)
        if (player_type(p) == 3u)
            return;                           /* a remote player: their own clock */
    for (p = 0; p < PLAYERS; p++)
        XB32(obj + 0x9Cu + 0x18u * p) = (uint32_t)now;
    if (now > (int32_t)XB32(obj + 0x84u))
        XB32(obj + 0x84u) = (uint32_t)now;
}

/* ── Judging at the press, exact step timing ─────────────────────────────
 * (instant_judge, RECOMP_INSTANT_JUDGE; exact_timing, RECOMP_EXACT_TIMING)
 *
 * The game's judging, sub_00040CF0, in ticks. A press is graded by press -
 * note: Perfect (4) -5..+5, Great (3) -11..+11, Good (2) -19..+18, Almost
 * (1) -23..+28, else 0. Its first loop stores now as a note's press whenever
 * all the note's arrows were pressed less than 40.7 ms ago and nothing is
 * stored, or the note is still to come, or a later press could still do
 * better. So the last press before a note counts, and an early press moves
 * toward the note for as long as it is live. Its second loop then shows and
 * scores the note once (sub_00040A80), when the result is final: at the
 * press if that is on or after the note, else 5, 11 or 18 ticks after the
 * note for Perfect or Great, Good, Almost.
 *
 * The grades are compiled into sub_00040CF0 many times over, always from the
 * stored press. So the hook stores the press itself, before the original
 * runs with its pressed mask emptied, and everything the game derives from
 * it (score, combo, freezes, versus modes) agrees. With either option on,
 * for players here only, a press is stored once, on the frame it is made (a
 * jump's on the frame of its last arrow): it no longer moves toward the note,
 * or into the window from before it. Then:
 *
 *  - exact_timing: the press stored is the note's tick plus the exact
 *    difference rounded to the nearest tick. The note's exact time is from
 *    its beat, the press's from the sample position. The whole-tick windows
 *    then end where they do on average on the console (Perfect +-5.5 ticks,
 *    36.7 ms) on every note, at any tempo.
 *  - instant_judge: the first press in a note's window is final. One press
 *    goes to one note, the nearest on its arrows. The note is scored and
 *    shown on that frame. In Challenge Mode (session +4 is 3, where
 *    sub_00040A80 asks the challenge's rules) it waits while an earlier note
 *    can still be hit or is not scored yet, at most 29 ticks: else the note
 *    after a skipped one raised the combo before the miss ended it, and broke
 *    a rule such as "combo no higher than 10".
 *
 * The hook calls sub_00040A80 after the original (which copies last frame's
 * life and combo first, for the announcer) and drops the original's own call
 * for those notes. Misses, freezes and other players stay the original's. */
extern void sub_00040CF0_gen(void);
extern void sub_00040A80_gen(void);

enum { MAX_NOTES = 16384 };
typedef struct {
    int      on;
    uint32_t notes, count, lo;                /* lo: notes before it are done with */
    int32_t  last_now;
    uint16_t claimed;                         /* arrows whose press a note took */
    uint16_t mask;                            /* kept while the original runs */
    float    pressed[16];
    uint8_t  fired[MAX_NOTES];                /* scored by the hook */
    uint8_t  waited[MAX_NOTES];               /* held back for an earlier note */
} Judge;
static Judge g_judge[PLAYERS];
static int g_judge_own;                       /* the original runs under the hook */

static int grade_diff(int32_t d)
{
    return d < -23 ? -1 : (d >= -5 && d <= 5) ? 4 : (d >= -11 && d <= 11) ? 3
         : (d >= -19 && d <= 18) ? 2 : d <= 28 ? 1 : 0;
}

static int note_grade(uint32_t rec)
{
    uint32_t press = XB32(rec + 0x10u);

    return press == 0xFFFFFFFFu ? -1 : grade_diff((int32_t)(press - XB32(rec + 8u)));
}

/* The original shows a stored press on the first frame after this tick. */
static int32_t final_after(uint32_t rec, int grade)
{
    int32_t note = (int32_t)XB32(rec + 8u), press = (int32_t)XB32(rec + 0x10u);

    if (press >= note)
        return press;
    return note + (grade >= 3 ? 5 : grade == 2 ? 11 : 18);
}

/* A note's exact time from its beat; its own tick where that does not round
 * down to it. */
static double note_exact(uint32_t obj, uint32_t rec)
{
    uint32_t tab = obj + 0x1Cu, beats = XB32(tab + 8u), ticks = XB32(tab + 0x18u);
    int32_t n = (int32_t)XB32(tab), k;
    int32_t beat = (int32_t)XB32(rec + 0xCu), tick = (int32_t)XB32(rec + 8u);

    for (k = 0; k < n - 1; k++) {
        int32_t b0 = (int32_t)XB32(beats + 4u * (uint32_t)k);
        int32_t b1 = (int32_t)XB32(beats + 4u * (uint32_t)k + 4u);
        int32_t t0 = (int32_t)XB32(ticks + 4u * (uint32_t)k);
        int32_t t1 = (int32_t)XB32(ticks + 4u * (uint32_t)k + 4u);

        if (b1 > b0 && beat >= b0 && (beat < b1 || k + 2 == n)) {
            double x = (double)t0 + (double)(beat - b0) * (double)(t1 - t0) / (double)(b1 - b0);
            return x >= (double)tick && x < (double)tick + 1.0 ? x : (double)tick;
        }
    }
    return (double)tick;
}

/* This frame's song time less the note's, as the game would store it. */
static int32_t press_diff(uint32_t obj, uint32_t rec, int32_t now)
{
    if (!g_exact_timing)
        return now - (int32_t)XB32(rec + 8u);
    return (int32_t)floor(g_song_exact - note_exact(obj, rec) + 0.5);
}

/* Another note not judged yet, sharing an arrow, is nearer to this press
 * (the earlier one on a tie). */
static int nearer_note(const Judge *j, uint32_t i, int32_t now, uint16_t mask)
{
    int32_t mine = abs(now - (int32_t)XB32(j->notes + NOTE_SIZE * i + 8u)), d;
    uint32_t k, rec;

    for (k = i; k-- > j->lo;) {
        rec = j->notes + NOTE_SIZE * k;
        d = now - (int32_t)XB32(rec + 8u);
        if (d > 28)
            break;
        if ((XB16(rec) & mask) && XB32(rec + 0x10u) == 0xFFFFFFFFu && abs(d) <= mine)
            return 1;
    }
    for (k = i + 1; k < j->count; k++) {
        rec = j->notes + NOTE_SIZE * k;
        d = now - (int32_t)XB32(rec + 8u);
        if (d < -23)
            break;
        if ((XB16(rec) & mask) && XB32(rec + 0x10u) == 0xFFFFFFFFu && abs(d) < mine)
            return 1;
    }
    return 0;
}

/* An arrow has two buttons on a controller, the D-pad and a face button (X
 * left, A down, Y up, B right), and the game reads the two as one arrow. So
 * with one of them already down (a D-pad held into a diagonal by the thumb
 * on a freeze arrow), pressing the other was no press at all, and the note
 * could not be hit (the user's ddrultramix2-input-bug.mp4, 2026-12-11).
 * Here the second button down counts as a new press, as StepMania counts
 * each button, for every player on this machine. Option both_buttons
 * (RECOMP_BOTH_BUTTONS, default on; off in the Original Game preset).
 *
 * The buttons are the game's own record of each controller, as it read them
 * this frame (0x0028DD00 + 0xBC * port: +0 u16 buttons, +2 the analog ones,
 * down above 30, +0xB8 type, 2 a dance pad), and the ports are those
 * sub_0003F1E0 makes the arrows from: the player's (session +0x4C + 0x48*p)
 * with 4 arrows; with 8 the two at 0x0027BBD0 + 16*p, four arrows each, or by
 * the game's double setting [0x0027B23A] 2 the player's own, its thumbsticks
 * the other four; with 16 all four there. In the other double settings the
 * D-pad and the face buttons are different arrows, so nothing is added; nor
 * on a dance pad, or with the game's face buttons off ([0x0027B23C]), where
 * the game reads the D-pad alone. */
enum { PAD_RECORDS = 0x0028DD00, PAD_SIZE = 0xBC, PORT_TABLE = 0x0027BBD0 };

static uint16_t second_button(uint32_t p)
{
    static const uint16_t dpad[4] = { 0x0004u, 0x0002u, 0x0001u, 0x0008u };
    static const uint8_t face[4] = { 2u, 0u, 3u, 1u };   /* X A Y B */
    static uint8_t prev[PLAYERS][4];
    uint32_t ses = XB32(SESSION_PTR), layout = XB32(ses + 0x154u), k, n, pads;
    uint32_t own = XB32(ses + 0x4Cu + 0x48u * p), style = (uint8_t)XB8(0x0027B23Au);
    uint16_t extra = 0;

    pads = layout == 0u ? 1u : layout == 1u ? (style == 0u ? 2u : style == 2u ? 1u : 0u) : 4u;
    for (n = 0; n < pads; n++) {
        uint32_t port = pads == 1u ? own : XB32(PORT_TABLE + 16u * p + 4u * n);
        uint32_t pad = PAD_RECORDS + PAD_SIZE * port;
        uint8_t cur = 0, now;

        if (port >= 4u || XB32(pad + 0xB8u) == 2u || !XB8(0x0027B23Cu)) {
            prev[p][n] = 0;
            continue;
        }
        for (k = 0; k < 4u; k++) {
            if (XB16(pad) & dpad[k]) cur |= (uint8_t)(1u << k);
            if ((uint8_t)XB8(pad + 2u + face[k]) > 30u) cur |= (uint8_t)(0x10u << k);
        }
        now = (uint8_t)(cur & ~prev[p][n]);
        for (k = 0; k < 4u; k++) {
            uint8_t d = (uint8_t)(1u << k), f = (uint8_t)(0x10u << k);
            if (((now & d) && (prev[p][n] & f)) || ((now & f) && (prev[p][n] & d)))
                extra |= (uint16_t)(1u << (4u * n + k));
        }
        prev[p][n] = cur;
    }
    return g_both_buttons ? extra : 0u;
}

static void judge_before(uint32_t obj, uint32_t p)
{
    Judge *j = &g_judge[p];
    uint32_t blk = obj + 0xF4u + 0x8Cu * p, clock = obj + 0x94u + 0x18u * p, i;
    uint32_t notes = XB32(obj + 0x328u + 0xB0u * p), end = XB32(obj + 0x32Cu + 0xB0u * p);
    uint32_t count = notes && end > notes ? (end - notes) / NOTE_SIZE : 0u;
    int32_t now = (int32_t)XB32(clock), prev = (int32_t)XB32(clock + 4u);
    uint16_t avail, fresh = XB16(blk + 6u), extra;

    if (!j->on || j->notes != notes || j->count != count || now < j->last_now) {
        /* A new song, or an option just turned on: what the original has
         * shown already is done. */
        memset(j, 0, sizeof *j);
        j->notes = notes;
        j->count = count;
        for (i = 0; i < count && i < MAX_NOTES; i++) {
            uint32_t rec = notes + NOTE_SIZE * i;
            int g = note_grade(rec);
            if (g >= 1 && final_after(rec, g) < prev)
                j->fired[i] = 1;
        }
    }
    j->on = count > 0 && count <= MAX_NOTES;
    j->last_now = now;
    if (!j->on)
        return;

    extra = second_button(p);
    fresh |= extra;
    for (i = 0; i < 16u; i++)                 /* +0x4C: each arrow's press time, set */
        if (extra & (1u << i))                /* as the game sets it on a press, to */
            XBF(blk + 0x4Cu + 4u * i) = XBF(blk + 0x0Cu + 4u * i); /* +0x0C: held now */
    j->claimed &= (uint16_t)~fresh;           /* pressed again: a new press */
    j->mask = XB16(blk + 2u);
    avail = j->mask | extra;                  /* +2: arrows pressed in the last 7 ticks */
    if (g_instant_judge)
        avail &= (uint16_t)~j->claimed;
    for (i = j->lo; i < count; i++) {
        uint32_t rec = notes + NOTE_SIZE * i, note = XB32(rec + 8u);
        uint16_t m = XB16(rec);
        int stored = XB32(rec + 0x10u) != 0xFFFFFFFFu;
        int32_t d;

        if (now < (int32_t)note - 24)
            break;
        if (!(fresh & m) || (avail & m) != m || j->fired[i])
            continue;
        d = press_diff(obj, rec, now);
        if (d < -23 || d > 28)
            continue;
        if (g_instant_judge) {
            if (stored || nearer_note(j, i, now, m))
                continue;
            j->claimed |= m;
            avail &= (uint16_t)~m;
        } else if (stored && d >= 0) {
            int g = note_grade(rec);
            if (g == 4 || (g == 3 && d > 5) || (g == 2 && d > 11) || (g == 1 && d > 18))
                continue;                     /* final */
        }
        XB32(rec + 0x10u) = note + (uint32_t)d;
    }
    XB16(blk + 2u) = 0;                       /* nothing left for the original to store */
    for (i = 0; i < 16u; i++)
        j->pressed[i] = XBF(blk + 0x4Cu + 4u * i);
}

static void judge_after(uint32_t obj, uint32_t p)
{
    Judge *j = &g_judge[p];
    uint32_t blk = obj + 0xF4u + 0x8Cu * p, ses = XB32(SESSION_PTR), i, b;
    uint32_t layout = XB32(ses + 0x154u), cols = layout == 0u ? 4u : layout == 1u ? 8u : 16u;
    int32_t now = j->last_now;
    /* Out of a versus game: the original scores nothing more for them. */
    int out = XB32(ses + 4u) == 2u && XB32(ses + 0x1E8u) == 1u &&
              XB32(obj + 0x3C4u + 0xB0u * p) != 0u;
    int in_order = XB32(ses + 4u) == 3u, open = 0;

    if (!j->on)
        return;
    XB16(blk + 2u) = j->mask;
    for (b = 0; b < 16u; b++)
        XBF(blk + 0x4Cu + 4u * b) = j->pressed[b];
    for (i = j->lo; i < j->count; i++) {
        uint32_t rec = j->notes + NOTE_SIZE * i, r[8];
        int32_t note = (int32_t)XB32(rec + 8u);
        uint16_t m = XB16(rec);
        int g;

        if (now < note - 24)
            break;
        g = m ? note_grade(rec) : 0;
        if (in_order && open && g >= 1 && !j->fired[i]) {
            j->waited[i] = 1;
        } else if (g >= 1 && !j->fired[i] && (g_instant_judge || now > final_after(rec, g))) {
            j->fired[i] = 1;
            if (!out) {
                r[0] = g_eax; r[1] = g_ecx; r[2] = g_edx; r[3] = g_ebx;
                r[4] = g_esp; r[5] = g_ebp; r[6] = g_esi; r[7] = g_edi;
                g_esp -= 4; XB32(g_esp) = cols;
                g_esp -= 4; XB32(g_esp) = i;
                g_esp -= 4; XB32(g_esp) = p;
                g_esp -= 4; XB32(g_esp) = 0;  /* a return address its ret pops */
                g_ecx = obj;
                sub_00040A80_gen();
                g_eax = r[0]; g_ecx = r[1]; g_edx = r[2]; g_ebx = r[3];
                g_esp = r[4]; g_ebp = r[5]; g_esi = r[6]; g_edi = r[7];
                if (g >= 3 && !j->waited[i])  /* as the original: the press is used up */
                    for (b = 0; b < cols; b++)
                        if (m & (1u << b))
                            XBF(blk + 0x4Cu + 4u * b) = 0.0f;
            }
        }
        /* A miss (0) was scored by the original, which ran before this. */
        if (m && (g >= 1 ? !j->fired[i] : g < 0 && now <= note + 28))
            open = 1;
        if (i == j->lo && now > note + 40 && (g < 1 || j->fired[i]))
            j->lo++;
    }
}

void sub_00040CF0(void)
{
    uint32_t obj = g_ecx, p;
    int own = g_instant_judge || g_exact_timing, used[PLAYERS];

    for (p = 0; p < PLAYERS; p++) {
        used[p] = own && player_type(p) == 1u;
        if (used[p])
            judge_before(obj, p);
    }
    g_judge_own = own;
    sub_00040CF0_gen();
    g_judge_own = 0;
    for (p = 0; p < PLAYERS; p++) {
        int32_t now = (int32_t)XB32(obj + 0x94u + 0x18u * p);

        if (used[p])
            judge_after(obj, p);
        else if (g_judge[p].on && (now > g_judge[p].last_now + 60 || now < g_judge[p].last_now))
            g_judge[p].on = 0;                /* turned off: nothing it scored is left */
    }
}

/* Scores a note: ecx the play object; player, note and number of arrows on
 * the stack (ret 0xC). The original's call for a press the hook scores is
 * dropped. */
void sub_00040A80(void)
{
    if (XB32(g_esp) == 0x000412CDu) {
        uint32_t p = XB32(g_esp + 4u), i = XB32(g_esp + 8u);

        if (p < PLAYERS && g_judge[p].on && i < g_judge[p].count &&
            g_judge[p].notes == XB32(g_ecx + 0x328u + 0xB0u * p) &&
            (g_judge[p].fired[i] ||
             (g_judge_own && player_type(p) == 1u &&
              note_grade(g_judge[p].notes + NOTE_SIZE * i) >= 1))) {
            g_esp += 4u + 0xCu;
            return;
        }
    }
    sub_00040A80_gen();
}

/* Judging at the press, drawn. sub_00034CD0 draws a player's notes: one whose
 * result is final (sub_0003F6E0) and Perfect or Great is replaced by its
 * flash, timed from the press, or from note + 5 for an early Great. At its
 * three questions, a press already made is final now; a long freeze's only
 * from its note on, where the game pins it to the receptor. For an early
 * Great the note's tick reads as the press's while the flash is timed. */
extern void sub_00034CD0_gen(void);
extern void sub_0003F680_gen(void);
extern void sub_0003F6E0_gen(void);

static int g_draw_local;
static uint32_t g_tick_at, g_tick_was;

static void tick_back(void)
{
    if (g_tick_at)
        XB32(g_tick_at) = g_tick_was;
    g_tick_at = 0;
}

void sub_00034CD0(void)
{
    uint32_t p = XB32(g_esp + 4u);

    g_draw_local = g_instant_judge && p < PLAYERS && player_type(p) == 1u;
    sub_00034CD0_gen();
    tick_back();
    g_draw_local = 0;
}

void sub_0003F6E0(void)
{
    uint32_t ret = XB32(g_esp), rec = XB32(g_esp + 4u);
    int32_t now = (int32_t)XB32(g_esp + 8u);

    tick_back();
    if (g_draw_local && (ret == 0x00035917u || ret == 0x00035708u ||
                         (ret == 0x0003543Au && now >= (int32_t)XB32(rec + 8u))) &&
        note_grade(rec) >= 1 && (int32_t)XB32(rec + 0x10u) <= now) {
        g_eax = 1;
        g_esp += 4;
        return;
    }
    sub_0003F6E0_gen();
}

void sub_0003F680(void)
{
    uint32_t ret = XB32(g_esp), rec = XB32(g_esp + 4u);

    tick_back();
    sub_0003F680_gen();
    if (g_draw_local && g_eax == 3u && (ret == 0x00035987u || ret == 0x00035726u) &&
        (int32_t)XB32(rec + 0x10u) < (int32_t)XB32(rec + 8u)) {
        g_tick_at = rec + 8u;
        g_tick_was = XB32(g_tick_at);
        XB32(g_tick_at) = XB32(rec + 0x10u);
    }
}

/* The frame's input blocks (sub_0003F1E0, between the clock and the judging):
 * the step log records them, or a replay sets them (step_log.c). */
extern void sub_0003F1E0_gen(void);
void step_log_frame(uint32_t obj, double exact);

void sub_0003F1E0(void)
{
    uint32_t obj = g_ecx;

    sub_0003F1E0_gen();
    step_log_frame(obj, g_song_exact);
}

/* ── Assist sounds on time under Audio sync ─────────────────────────────
 *
 * sub_00033030 starts the metronome (0x23, 0x24) and the clap (0x25) when the
 * song's tick, plus a fixed lead, reaches a beat or note: after last frame's
 * tick and up to this one's, so once each (Ultramix 1's repeated claps are
 * not in this game). With audio_sync the tick is where the listener is, and
 * a sound started now is heard the output's lag later. So it sees both ticks
 * moved forward by that lag. Last frame's end is remembered, so a lag that
 * drifts neither repeats nor skips one. */
extern void sub_00033030_gen(void);

void sub_00033030(void)
{
    extern double hle_dsound_heard_lag_ms(void);      /* 0 with audio_sync off */
    static uint32_t last_obj, last_cur, last_end;
    uint32_t obj = g_ecx, cur0 = XB32(obj + 0x64u), prev0 = XB32(obj + 0x68u), cur, prev;
    double lag = hle_dsound_heard_lag_ms();
    uint32_t ahead = lag > 0.0 && lag < 500.0 ? (uint32_t)(lag * 0.15 + 0.5) : 0u;

    cur = cur0 + ahead;
    prev = prev0 + ahead;
    if (obj == last_obj && prev0 == last_cur && (int32_t)(last_end - prev0) >= 0 &&
        (int32_t)(last_end - prev0) <= 150)
        prev = last_end;
    if ((int32_t)(cur - prev) < 0)
        cur = prev;                           /* the lag fell: wait for it */
    last_obj = obj;
    last_cur = cur0;
    last_end = cur;
    XB32(obj + 0x64u) = cur;
    XB32(obj + 0x68u) = prev;
    sub_00033030_gen();
    XB32(obj + 0x64u) = cur0;
    XB32(obj + 0x68u) = prev0;
}

/* ── Fast loading (fast_loading; RECOMP_FAST_LOADING) ────────────────────
 *
 * The game is a list of tasks ([0x0028B5E4] to [0x0028B5E8]); sub_0001A8F0
 * updates each once a frame (vtable +4; al = 1: finished, taken off the list).
 * Before play, the play task calls sub_0002B300 (ecx the play object, the slot
 * of its state on the stack, ret 4) once a frame, which goes through nine
 * states and answers al = 1 when the song is ready. Most of them wait for
 * another task, which takes one step an update.
 *
 * On, it is run on while its states move. In states 4 and 5, which wait for
 * the arrow and stage graphics, those loaders are updated again after the
 * list's own pass, for up to 8 ms of the frame. The rest is the loading
 * screen opening, the menu music fading and the song being buffered. At 60
 * fps a song loads in 1.1-1.4 s instead of 2.3-2.7. Off, the original runs
 * as it is: a higher frame rate loads faster (1.0-1.3 s at 360 fps).
 * RECOMP_LOAD_LOG=1 prints how long each load took. */
extern void sub_0002B300_gen(void);
extern void sub_0001A8F0_gen(void);
extern void sub_0001A860(void);
extern int64_t xbox_KeQueryPerformanceCounter(void);          /* LARGE_INTEGER */
extern int64_t xbox_KeQueryPerformanceFrequency(void);
recomp_func_t recomp_lookup(uint32_t xbox_va);

static uint32_t g_load_state = 0xFFFFFFFFu;   /* sub_0002B300's, this frame */

/* The state at a slot of a task's state list (+0xC begin, +0x10 end). */
static uint32_t task_state(uint32_t task, uint32_t slot)
{
    uint32_t at = XB32(task + 0xCu) + 4u * slot;

    return XB32(task + 0xCu) && at < XB32(task + 0x10u) ? XB32(at) : 0u;
}

void sub_0002B300(void)
{
    static int64_t began;
    static unsigned frames;
    uint32_t ret = XB32(g_esp), slot = XB32(g_esp + 4u), obj = g_ecx, s0, s1;
    int i, done;

    if (!frames++)
        began = xbox_KeQueryPerformanceCounter();
    for (i = 0;; i++) {
        s0 = task_state(obj, slot);
        s1 = task_state(obj, slot + 1u);
        g_ecx = obj;
        sub_0002B300_gen();
        done = (g_eax & 0xFFu) == 1u;
        if (done || !g_fast_loading || i == 64 ||
            (task_state(obj, slot) == s0 && task_state(obj, slot + 1u) == s1))
            break;                            /* ready, or it waits */
        g_esp -= 4; XB32(g_esp) = slot;       /* call it again */
        g_esp -= 4; XB32(g_esp) = ret;
    }
    g_load_state = done ? 0xFFFFFFFFu : task_state(obj, slot);
    if (done) {
        const char *v = getenv("RECOMP_LOAD_LOG");
        if (v && *v && strcmp(v, "0"))
            fprintf(stderr, "[DDR] song loaded: %.0f ms, %u frames\n",
                    (double)(xbox_KeQueryPerformanceCounter() - began) * 1000.0 /
                    (double)xbox_KeQueryPerformanceFrequency(), frames);
        frames = 0;
    }
}

/* Updates a task again as sub_0001A8F0 does; 0 when it is not on the list or
 * has nothing more to load. */
static int update_again(uint32_t task, uint32_t loaded_state)
{
    uint32_t at = XB32(0x0028B5E4u), end = XB32(0x0028B5E8u), r[8], done;
    recomp_func_t fn;

    while (at < end && XB32(at) != task)
        at += 4u;
    if (!task || at >= end || XB8(task + 4u) || task_state(task, 0) == loaded_state)
        return 0;
    fn = recomp_lookup(XB32(XB32(task) + 4u));
    if (!fn)
        return 0;
    r[0] = g_eax; r[1] = g_ecx; r[2] = g_edx; r[3] = g_ebx;
    r[4] = g_esp; r[5] = g_ebp; r[6] = g_esi; r[7] = g_edi;
    g_esp -= 4; XB32(g_esp) = 0;              /* a return address its ret pops */
    g_ecx = task;
    fn();
    done = g_eax & 0xFFu;
    XB8(task + 5u) = (int8_t)done;
    if (done == 1u && !XB8(task + 4u)) {
        g_esp = r[4] - 4u; XB32(g_esp) = 0;
        g_ecx = task;
        sub_0001A860();                       /* off the list */
    }
    g_eax = r[0]; g_ecx = r[1]; g_edx = r[2]; g_ebx = r[3];
    g_esp = r[4]; g_ebp = r[5]; g_esi = r[6]; g_edi = r[7];
    return done != 1u;
}

/* ── Held-button repeats at their 60 fps rhythm ─────────────────────────
 *
 * Seven functions (sub_00046930 and its like up to sub_00046FB0, one for each
 * direction, thumbstick or button) answer "pressed, or held long enough to
 * repeat" for every list, the song wheel and Edit Mode. Each takes its delay
 * and repeat in ms from one table, four kinds at 0x0027AE08: (300, 30),
 * (400, 60), (500, 150), (750, 300), and starts its wait again at the frame
 * it fired. So at 60 fps a wait lasts whole frames: 60 ms took 4, 66.7 ms, and
 * 30 ms took 2, 33.3 ms. Above it they took 60 and 30 ms, about 10% quicker.
 *
 * Here the table holds the whole 60 Hz frames each wait took at 60 fps, less
 * 1 ms for the clock's whole-ms jitter, as in Ultramix 1 (its sub_000506C0):
 * at 60 fps it fires on the same frame as before, above 60 at the same time.
 * RECOMP_SLIDE_LOG=1 prints each repeat. */
static int slide_log(void);

static void repeat_waits(void)
{
    enum { TABLE = 0x0027AE08, WAITS = 0x0028C7A4 };
    static const uint32_t was[8] = { 300, 30, 400, 60, 500, 150, 750, 300 };
    static uint32_t start[28];
    uint32_t i;

    if (XB32(TABLE + 4u) == was[1]) {
        for (i = 0; i < 8u; i++)
            XB32(TABLE + 4u * i) = (was[i] * 60u + 999u) / 1000u * 1000u / 60u - 1u;
    }
    if (!slide_log())
        return;
    for (i = 0; i < 28u; i++) {               /* 7 functions, 4 ports: wait, its start */
        uint32_t at = WAITS + 0x24u * (i / 4u) + 8u * (i % 4u), wait = XB32(at), now = XB32(at + 4u), k;

        for (k = 1; k < 8u && XB32(TABLE + 4u * k) != wait; k += 2u)
            ;
        if (now != start[i] && k < 8u)
            fprintf(stderr, "[REPEAT] %u port %u at %u ms, %u ms since\n",
                    i / 4u, i % 4u + 1u, now, now - start[i]);
        start[i] = now;
    }
}

void sub_0001A8F0(void)
{
    repeat_waits();
    g_load_state = 0xFFFFFFFFu;
    sub_0001A8F0_gen();
    if (g_fast_loading && (g_load_state == 4u || g_load_state == 5u)) {
        int64_t end = xbox_KeQueryPerformanceCounter() + xbox_KeQueryPerformanceFrequency() / 125;
        int more = 1;

        while (more && xbox_KeQueryPerformanceCounter() < end)
            more = g_load_state == 4u
                 ? update_again(XB32(0x0028B60Cu), 0xFFFFFFFFu) | update_again(XB32(0x0028BDECu), 0xFFFFFFFFu)
                 : update_again(XB32(0x0028BDA8u), 9u);      /* 9: what state 5 waits for */
    }
}

/* ── Challenge Mode slides at any frame rate ─────────────────────────────
 *
 * Challenge Mode's two screens, the groups (sub_00024110, offset at
 * 0x0028B680) and a group's challenges with the rules panel (sub_000243A0,
 * 0x0028B684), slide in from 400 and out from 1. Each frame the game
 * multiplies the offset by max(frame ms, 10) / 100 on the way in and by
 * max(frame ms, 10) / 10 on the way out (for 500 ms). At 60 Hz that is 1/6
 * and 5/3 a frame. Above it the slide in takes as many frames, so less time,
 * and from 100 fps the slide out stands still until the screen goes.
 *
 * In frames shorter than 60 Hz's the offset is given the factor for the time
 * that passed instead: (1/6 or 5/3) ^ (ms * 60 / 1000). At 60 fps and below
 * the game's own steps are kept. RECOMP_SLIDE_LOG=1 prints the offsets. */
extern void sub_00024110_gen(void);
extern void sub_000243A0_gen(void);

static int slide_log(void)
{
    static int log = -1;

    if (log < 0) {
        const char *v = getenv("RECOMP_SLIDE_LOG");
        log = v && *v && strcmp(v, "0");
    }
    return log;
}

static void slide(void (*body)(void), uint32_t at, uint32_t state_in, int steps_last)
{
    uint32_t task = g_ecx, ms = XB32(0x00291644u), state = task_state(task, 0);
    int in = state == state_in;
    int out = state == state_in + 1u && task_state(task, 1) == 1u;
    float was = XBF(at);

    if ((in || out) && ms < 16u) {
        float now = was * (float)pow(in ? 1.0 / 6.0 : 5.0 / 3.0, ms * 0.06);

        if (out && steps_last) {              /* drawn, then multiplied */
            body();
            XBF(at) = now;
        } else {                              /* multiplied, then drawn */
            XBF(at) = now * (in ? 100.0f : 10.0f) / (float)(ms > 10u ? ms : 10u);
            body();
        }
    } else {
        body();
    }
    if (slide_log() && (in || out) && (out || XBF(at) > 0.5f))
        fprintf(stderr, "[SLIDE] %08X %s %.3f at %u ms, frame %u ms\n",
                at, in ? "in" : "out", XBF(at), XB32(0x00291640u), ms);
}

void sub_00024110(void) { slide(sub_00024110_gen, 0x0028B680u, 2u, 0); }
void sub_000243A0(void) { slide(sub_000243A0_gen, 0x0028B684u, 1u, 1); }

/* ── Edit Mode at any frame rate ─────────────────────────────────────────
 *
 * sub_00109340 (ecx the editor, also at [0x0028BDA4]) updates the chart once
 * a frame and counts frames throughout. Moving the cursor sets the 16-bit
 * pixel offset +0x10D400 (32 for a quarter note) and the step +0x10D402 (4;
 * 2 in a finer mode, 32 for the thumbstick). sub_001037A0, or sub_00103840
 * when +0x10D355 is set, then takes step * zoom (+0x10D353) off it a frame.
 * Also counted in frames: the held thumbstick (a quarter note a frame), the
 * zoom (sub_001033D0), a held arrow becoming a freeze arrow (+0x10D3EC, 24),
 * a held clear button ([0x002C11C4], 30) and a pause in input (+0x10D33C).
 *
 * In frames shorter than 60 Hz's the scroll takes the part of its step that is
 * due, and the rest moves only on frames where a 60 Hz one falls due. Presses
 * are read every frame. At 60 fps and below all of it runs as it was.
 * RECOMP_SLIDE_LOG=1 prints the offsets and the held-arrow count. */
extern void sub_00109340_gen(void);
extern void sub_001037A0_gen(void);
extern void sub_00103840_gen(void);
extern void sub_001033D0_gen(void);
extern void sub_0005AE50_gen(void);
extern void sub_0005ADF0_gen(void);

static int g_stick_off;                       /* the editor reads a centred stick */

/* 60 Hz frames of the guest clock (the 60 Hz frame wrappers below share it).
 * g_f60_tick is 1 on the frames where a 60 Hz frame falls due, at most once
 * each; g_f60 counts them. At 60 fps and below every frame is one. While a
 * wrapper has put g_f60 in the frame count, nothing is worked out again. */
static uint32_t g_f60, g_f60_frame;
static int g_f60_tick = 1, g_f60_depth;
static double g_f60_due;

static int f60_update(void)
{
    uint32_t now = XB32(0x0029164Cu), ms = XB32(0x00291644u);

    if (g_f60_depth || now == g_f60_frame)
        return g_f60_tick;
    g_f60_due = now == g_f60_frame + 1u ? g_f60_due + ms * 0.06 : 1.0;
    g_f60_frame = now;
    g_f60_tick = g_f60_due >= 0.5;
    g_f60_due -= g_f60_tick;
    if (g_f60_due > 0.49)                     /* a long frame is still one */
        g_f60_due = 0.49;
    g_f60 += (uint32_t)g_f60_tick;
    return g_f60_tick;
}

static int edit_tick(void) { return f60_update(); }

static void edit_scroll(void (*body)(void), int to_zero)
{
    static double rem;
    uint32_t ed = XB32(0x0028BDA4u), ms = XB32(0x00291644u);
    uint8_t step = (uint8_t)XB8(ed + 0x10D402u);
    int16_t was = (int16_t)XB16(ed + 0x10D400u), now;
    double px = step * (ms * 0.06) + rem;
    int k = (int)floor(px + 0.5);

    g_stick_off = 0;
    if (ms >= 16u) {
        rem = 0.0;
        body();
    } else {
        rem = px - k;
        if (k <= 0) {
            g_esp += 4;                       /* not called: pop its return address */
            return;
        }
        XB8(ed + 0x10D402u) = (int8_t)k;
        body();
        XB8(ed + 0x10D402u) = (int8_t)step;
        now = (int16_t)XB16(ed + 0x10D400u);
        if (to_zero && ((was > 0 && now < 0) || (was < 0 && now > 0)))
            XB16(ed + 0x10D400u) = 0;
        if (now == was)
            rem = 0.0;                        /* at rest */
    }
    if (slide_log() && (int16_t)XB16(ed + 0x10D400u) != was)
        fprintf(stderr, "[SLIDE] edit %d -> %d row %u at %u ms, frame %u ms\n", was,
                (int16_t)XB16(ed + 0x10D400u), XB16(ed + 0x10D368u), XB32(0x00291640u), ms);
}

void sub_001037A0(void) { edit_scroll(sub_001037A0_gen, 1); }
void sub_00103840(void) { edit_scroll(sub_00103840_gen, 0); }

void sub_001033D0(void)
{
    if (edit_tick())
        sub_001033D0_gen();
    else
        g_esp += 4;
}

/* The thumbstick's y and x (ret 4). */
void sub_0005AE50(void)
{
    if (g_stick_off) { g_eax = 0; g_esp += 8; }
    else sub_0005AE50_gen();
}

void sub_0005ADF0(void)
{
    if (g_stick_off) { g_eax = 0; g_esp += 8; }
    else sub_0005ADF0_gen();
}

void sub_00109340(void)
{
    uint32_t ed = g_ecx, pause = XB32(ed + 0x10D33Cu);
    uint16_t clear = XB16(0x002C11C4u);
    int tick = edit_tick();

    g_stick_off = !tick;
    sub_00109340_gen();
    g_stick_off = 0;
    if (!tick) {                              /* take this frame's counts back */
        XB32(ed + 0x10D3ECu) -= 1u;
        if ((int32_t)pause > 0 && XB32(ed + 0x10D33Cu) == pause - 1u)
            XB32(ed + 0x10D33Cu) = pause;
        if (clear && XB16(0x002C11C4u) == (uint16_t)(clear + 1u))
            XB16(0x002C11C4u) = clear;        /* from 0 it acts once, then counts */
    }
    if (slide_log() && XB8(ed + 0x10D3F3u))
        fprintf(stderr, "[SLIDE] arrow held %u at %u ms\n", XB32(ed + 0x10D3ECu), XB32(0x00291640u));
}

/* ── Frame-counted effects at any frame rate ──────────────────────────────
 *
 * These read the frame count [0x0029164C] rather than the clock, so above
 * 60 fps they ran faster:
 *   sub_00065350  results: the grade letter zooms in over 10 frames (its own
 *                 count, +0x18) and spins 0.02 rad a frame
 *   sub_00065660  results: the sweeping line (60 frames), the two turning
 *                 rings (153 and 111 frames)
 *   sub_0008A4D0  results: the score counting up, with a tick sound on every
 *                 other frame (500 a second at 1,000 fps)
 *   sub_0002A420  the static (noise) between screens: noise on even frames
 *   sub_00036E80, sub_0003D990  song screen: a counter and a part of the
 *                 screen that flash on odd frames
 * Each runs with the count of 60 Hz frames of the guest clock in the frame
 * count, so the effects keep their 60 fps speed (in 60 Hz steps).
 *
 * sub_0003FFE0 (from sub_00040CF0, each frame of play, and the results)
 * moves each player's shown score toward the score by score gap * frame ms /
 * 100, whole numbers, and the life gauge (+0x364) a tenth of the way a frame.
 * Uncapped the gauge jumped, and in frames under 10 ms a score gap of 10 to
 * 100 / ms points rounded to 0 and stood still (up to 99 points short at 1 ms
 * frames). It runs on the 60 Hz frames only, with the ms since its last run.
 * sub_000895D0, below, is the same kind of step on the results screen. */
extern void sub_00065350_gen(void);
extern void sub_00065660_gen(void);
extern void sub_0008A4D0_gen(void);
extern void sub_0002A420_gen(void);
extern void sub_00036E80_gen(void);
extern void sub_0003D990_gen(void);
extern void sub_0003FFE0_gen(void);
extern void sub_000895D0_gen(void);

static void frames60(void (*body)(void))
{
    uint32_t real = XB32(0x0029164Cu);

    f60_update();
    g_f60_depth++;
    XB32(0x0029164Cu) = g_f60;
    body();
    XB32(0x0029164Cu) = real;
    g_f60_depth--;
}

void sub_00065660(void) { frames60(sub_00065660_gen); }
void sub_0008A4D0(void) { frames60(sub_0008A4D0_gen); }
void sub_0002A420(void) { frames60(sub_0002A420_gen); }
void sub_00036E80(void) { frames60(sub_00036E80_gen); }
void sub_0003D990(void) { frames60(sub_0003D990_gen); }

void sub_00065350(void)
{
    uint32_t obj = g_ecx, list = XB32(obj + 0xCu);
    int32_t n = (int32_t)XB32(obj + 0x18u);
    int held = list && XB32(list) == 1u && !f60_update();

    if (held)                                 /* its +1 then keeps the count */
        XB32(obj + 0x18u) = (uint32_t)(n - 1);
    frames60(sub_00065350_gen);
    if (held && (int32_t)XB32(obj + 0x18u) == n - 1)
        XB32(obj + 0x18u) = (uint32_t)n;      /* it did not count: put it back */
}

void sub_0003FFE0(void)
{
    static uint32_t ms_since;
    uint32_t ms = XB32(0x00291644u);

    ms_since += ms;
    if (!f60_update()) {
        g_esp += 4;                           /* not called: pop its return address */
        return;
    }
    XB32(0x00291644u) = ms_since;
    ms_since = 0;
    sub_0003FFE0_gen();
    XB32(0x00291644u) = ms;
}

/* sub_000895D0 (results, from sub_0008B870, ret 4) draws a panel each frame
 * and moves a whole number (+0x1C68 toward +0x1C6C) by gap * frame ms / 200,
 * rounded toward 0, so it stops short by up to 200 / ms (12 at 60 fps, 199 at
 * 1 ms frames), and a float (+0x1C70 toward +0x1C74) the same way. It is drawn
 * every frame, but sees the ms of the 60 Hz frames only: the ms since the last
 * one on the frames where one falls due, 0 on the others. */
void sub_000895D0(void)
{
    static uint32_t ms_since;
    uint32_t ms = XB32(0x00291644u);

    ms_since += ms;
    if (f60_update()) {
        XB32(0x00291644u) = ms_since;
        ms_since = 0;
    } else {
        XB32(0x00291644u) = 0u;
    }
    sub_000895D0_gen();
    XB32(0x00291644u) = ms;
}

/* For step_log.c. */
int32_t ddr_grade_of(uint32_t press, uint32_t note)
{
    return press == 0xFFFFFFFFu ? -1 : grade_diff((int32_t)(press - note));
}

void ddr_options(int *instant, int *exact, int *smooth)
{
    *instant = g_instant_judge != 0;
    *exact = g_exact_timing != 0;
    *smooth = g_smooth_scroll != 0;
}

static int option(const char *env, const char *key, int dflt)
{
    const char *v = recomp_config_lookup(env, key);

    return !v || !*v ? dflt : strcmp(v, "0") != 0 && strcmp(v, "off") != 0;
}

/* ── Precise clock in long sessions (precise_clock; RECOMP_PRECISE_CLOCK) ─
 *
 * The game's clock is whole ms since it started (0x00291640), and animations ask
 * for it in seconds. Where that is worked out and used on the x87 stack it is
 * exact. Where it is first put in a float it is not: a float holds 24 bits, so
 * past 4.5 hours it moves in steps of 2 ms, past 9 hours 4, past 18 hours 8,
 * and what is drawn from it moves unevenly. The console does the same.
 * The places that do this were found by listing every conversion of the
 * clock to a float. With the option on, each one that is drawn works its
 * difference out again from the clock itself: exact_now() knows the value by
 * its being the clock rounded to a float, and leaves any other alone.
 * Start times kept in memory stay floats. They are read back as stored, so
 * that shifts an animation as a whole by at most half a step, and stays even. */
volatile int g_precise_clock = 1;

#define RECOMP_FLOAT_SUB_HOOK(va)             /* read by recompose's manual_scan.py */
RECOMP_FLOAT_SUB_HOOK(0x0003F2E5)
RECOMP_FLOAT_SUB_HOOK(0x0003F305)
RECOMP_FLOAT_SUB_HOOK(0x0003F571)
RECOMP_FLOAT_SUB_HOOK(0x00107A90)

/* The clock times `scale`, unrounded, if `rounded` is that as a float. */
static int exact_now(float rounded, double scale, double *now)
{
    static const uint32_t clocks[] = { 0x00291640u };
    uint32_t i;

    for (i = 0; g_precise_clock && i < sizeof clocks / sizeof clocks[0]; i++) {
        *now = XB32(clocks[i]) * scale;
        if ((float)*now == rounded)
            return 1;
    }
    return 0;
}

float recomp_float_sub_hook(uint32_t va, float a, float b)
{
    double now;

    (void)va;
    return exact_now(a, 0.001f, &now) ? (float)(now - b) : a - b;
}

/* 0003F5E0 returns when an arrow was last pressed, in st(0). At 000351FB it is
 * taken from the clock, already a float, for the size of the arrow's flash:
 * what the clock lost in rounding is taken off here too. */
extern void sub_0003F5E0_gen(void);

void sub_0003F5E0(void)
{
    uint32_t ret = XB32(g_esp);

    sub_0003F5E0_gen();
    if (ret == 0x000351FBu && g_precise_clock) {
        double now = XB32(0x00291640u) * (double)0.001f;
        g_fp_stack[g_fp_top & 7u] += (double)(float)now - now;
    }
}

/* fmod(st(1), st(0)). At 000FF5E0: where the scrolling line of text is, -40
 * pixels a second since the game started, over its width. Kept as a float it
 * moves in steps of 1/8 pixel after 7 hours and 1/4 after 15. */
extern void sub_0015C7F2_gen(void);

void sub_0015C7F2(void)
{
    double *x = &g_fp_stack[(g_fp_top + 1u) & 7u], now;

    if (XB32(g_esp) == 0x000FF5E0u && exact_now((float)*x, -0.04f, &now))
        *x = now;
    sub_0015C7F2_gen();
}

/* sub_000219B0(quad, x, y, angle) turns a quad. Two callers give it 2 radians a
 * second since the game started, as a float: a degree a step after a day. The
 * same angle within one turn keeps its precision. */
extern void sub_000219B0_gen(void);

void sub_000219B0(void)
{
    uint32_t ret = XB32(g_esp);
    double now;

    if ((ret == 0x00021F21u || ret == 0x00022282u) && exact_now(XBF(g_esp + 0x10u), 0.002f, &now))
        XBF(g_esp + 0x10u) = (float)fmod(now, 6.283185307179586);
    sub_000219B0_gen();
}

/* ── In-game menu: options, presets and the first start's welcome ──────── */
void ddr_menu_install(void)
{
    extern void recomp_menu_add_title_option(const char *key, const char *label,
                                             const char *help, volatile int *value);
    extern void recomp_menu_add_preset(const char *name, const char *help,
                                       const char *const *settings);
    extern void recomp_menu_set_welcome(const char *title, const char *text);
    extern void step_log_install(void);       /* step_log.c: Debug > Save step logs */
    static const char *const k_original[] = {
        "frame_cap", "60", "frame_adaptive", "0", "vrr", "0", "resolution_scale", "1",
        "widescreen", "0", "smooth_scroll", "0", "instant_judge", "0", "exact_timing", "0",
        "fast_loading", "0", "both_buttons", "0", "precise_clock", "0",
        "low_latency", "0", "audio_sync", "1", NULL
    };
    static const char *const k_modern[] = {
        "frame_cap", "144", "frame_adaptive", "1", "vrr", "1", "resolution_scale", "3",
        "widescreen", "0", "smooth_scroll", "1", "instant_judge", "1", "exact_timing", "1",
        "fast_loading", "1", "both_buttons", "1", "precise_clock", "1",
        "low_latency", "1", "audio_sync", "1", NULL
    };

    g_smooth_scroll = option("RECOMP_SMOOTH_SCROLL", "smooth_scroll", 1);
    g_instant_judge = option("RECOMP_INSTANT_JUDGE", "instant_judge", 0);
    g_exact_timing = option("RECOMP_EXACT_TIMING", "exact_timing", 0);
    g_fast_loading = option("RECOMP_FAST_LOADING", "fast_loading", 0);
    g_both_buttons = option("RECOMP_BOTH_BUTTONS", "both_buttons", 1);
    g_precise_clock = option("RECOMP_PRECISE_CLOCK", "precise_clock", 1);
    fprintf(stderr, "[DDR] smooth_scroll %d, instant_judge %d, exact_timing %d, fast_loading %d, both_buttons %d, "
            "precise_clock %d\n", g_smooth_scroll, g_instant_judge, g_exact_timing, g_fast_loading,
            g_both_buttons, g_precise_clock);

    recomp_menu_add_title_option("instant_judge", "Judge steps at the press",
        "Off: the console's judging. The last press before a note counts, so a judgement shows "
        "only once no later press could change it (an early Perfect 33 ms after the note). "
        "On: the first press inside a note's window counts and shows at once, as in ITGMania "
        "and the arcade games. It is judged where you pressed: the console's habit of moving an "
        "early press up to 40 ms closer to its note is gone, so early and late steps are judged "
        "alike.",
        &g_instant_judge);
    recomp_menu_add_title_option("exact_timing", "Exact step timing",
        "Off: the console's timing. Notes and presses are rounded down to 1/150 s before they "
        "are compared, so where a window ends moves by up to 6.7 ms from one note to the next. "
        "On: each press is judged from the exact times, against the same windows (Perfect "
        "+-36.7 ms), so they stay put on every note at any tempo. The console also moves an "
        "early press up to 40 ms closer to its note; with this on it does not.",
        &g_exact_timing);
    recomp_menu_add_title_option("both_buttons", "Arrows on both D-pad and buttons",
        "Each arrow is on the D-pad and on a face button (X left, A down, Y up, B right). "
        "Off: the console's way, the two are one arrow, so with one already down (a thumb "
        "rolled into a diagonal) pressing the other does nothing and the note is missed. "
        "On: pressing the second one is a new step, on any player's controller. Only with "
        "\"Judge steps at the press\" or \"Exact step timing\" on.",
        &g_both_buttons);
    recomp_menu_add_title_option("smooth_scroll", "Smooth note scrolling",
        "On: the arrows are drawn from the music's exact position, so they move evenly. "
        "Off: the console's own motion, in steps of 1/32 of a beat.",
        &g_smooth_scroll);
    recomp_menu_add_title_option("fast_loading", "Fast loading",
        "On: the arrows and stage load as fast as your PC can read them, about a second less "
        "before each song. Off: the game's own pace, one step a frame.",
        &g_fast_loading);
    recomp_menu_add_title_option("precise_clock", "Precise clock in long sessions",
        "On: animations stay even however long the game has been running. Off: the console's "
        "way. It rounds its clock more the longer it runs, to 2 ms after 4.5 hours and 8 ms "
        "after 18, so some text, icons and arrow effects move unevenly. No difference in a short session.",
        &g_precise_clock);
    step_log_install();

    /* Original Game keeps the console's 60 fps. Modern PC runs at 144 (the
     * user's choice, 2026-12-21); what counts frames is held to 60 Hz above. */
    recomp_menu_add_preset("Original Game",
        "As on the console: 60 Hz with late frames waiting for the next vblank, 640x480, the "
        "arrows in the game's own steps, and the console's judging.",
        k_original);
    recomp_menu_add_preset("Modern PC",
        "144 fps, 3x resolution, smooth arrows, hits judged and shown the moment you press, exact timing, "
        "fast loading, and the lowest input latency.",
        k_modern);
    recomp_menu_set_welcome("Dance Dance Revolution Ultramix 2",
        "Press Esc or F1 at any time in the game to open this menu: display, controls, sound "
        "timing and more. Esc or F1 again closes it.");
}

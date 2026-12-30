/* ============================================================
 *  vm_jit_t2.c — the block translator for Thumb-2 (vm_jit_t2.h): a
 *  prototype. Each of the interpreter's hot blocks becomes code, its
 *  instructions one after another:
 *
 *    r0  the guest's registers (VmCpu's regs)
 *    r1  the instructions it may still retire (ctx->left), for the run
 *    r2, r3, r12, lr  scratch           r4-r9  the block's register map
 *    r10, r11  the data region's base and writable length less 8, for the run
 *    [sp]  the context (VmJitCtx: the regions), and at [sp, #4] the
 *          flops done, pushed with r4-r11 and lr by the entry the
 *          interpreter calls (vm_jit_run), which every block shares
 *
 *  The register map is each block's own: the guest registers it uses
 *  most, loaded as it starts if it reads them first, stored at each exit
 *  if it wrote them. Nothing stays in a register outside the translated
 *  code, so VmCpu's regs are the guest's whenever the interpreter runs.
 *
 *  A block here is a path the interpreter chose (vmblk_path, vm_core.c):
 *  on past branches, to their likelier side, and through jumps, calls and
 *  the returns from them. The other side of each branch leaves, out of
 *  line, giving back the instructions not run. A block that ends by going
 *  back to its own start is a loop: from one turn to the next it only
 *  takes the count again, its registers staying where they are.
 *
 *  Blocks chain: one takes its instruction count off r1 as it starts
 *  (and returns, the count put back, if that would go below 0), so an exit
 *  to a known PC can branch straight to that PC's block (the registers
 *  saved once, by the entry the interpreter calls, which every block
 *  shares). Each such exit returns to the interpreter at first, a BL to a
 *  shared stub with the PC in the word after it; the interpreter links it
 *  (vm_jit_link writes a B.W over the BL) once the block it goes to is
 *  translated. An indirect jump looks its target up in a table.
 *
 *  A load or store checks its address as the interpreter does: inline,
 *  against the data region (r10, r11), where nearly all of them go; on a
 *  miss, out of line, by a call to the shared check for its kind, which
 *  takes the region from the address's top two bits. Where that says no
 *  (a fault, SHARED, its L2 half) the block stops before the access and
 *  the interpreter runs it. An operation this doesn't translate (DOP_SLOW,
 *  division, MULHSU, a rounding mode not round to nearest even) stops the
 *  block the same way.
 *
 *  The F and D extensions run on the VFP (d0 to d2, or s0, s2, s4), as
 *  the interpreter's host path does: the same operation, so the same bits
 *  and the same flags in FPSCR (the interpreter sets FPSCR.DN, so a NaN
 *  result is RISC-V's canonical NaN, and takes the flags as it always
 *  does). Where the interpreter corrects the host (a multiply, divide or
 *  fused multiply-add result in the subnormal range, whose UF it takes
 *  from its software engine; a fused multiply-add's NaN, which it redoes;
 *  a single that isn't NaN-boxed) the code stops before writing the
 *  result, and the interpreter does it again: the host's flags it raised
 *  twice are the same flags. So every result and trap is the
 *  interpreter's own, and the code needs no knowledge of them.
 *
 *  It's C that writes bytes, so it builds on any host (to look at its
 *  output there); only a Thumb-2 host can run them.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "vm_jit_t2.h"
#include "vm/vm_core.h"

#include <stddef.h>
#include <string.h>

static uint8_t *g_buf;
static uint32_t g_size, g_used, g_epoch;       /* g_used: where the next block goes, in slice g_cur */
/* The code after the shared return and checks is slices of 4 KB (the last takes
 * what's left over; of a small buffer, four of a quarter each), filled one
 * after another. Once there's no free one, new blocks are refused, and the
 * interpreter runs them: throwing old code out to make room costs more than
 * that, since a program that doesn't fit wants it back at once. Now and then
 * the slice where the least time went makes way (vm_jit_evict_coldest). */
#define SLICE      4096u
#define MAX_SLICES 32u
static uint32_t g_slice[MAX_SLICES + 1], g_slices, g_cur;     /* slice i: g_slice[i] .. g_slice[i + 1] */
static uint32_t g_span;                        /* a slice's size, but for the last */
static uint32_t g_free, g_refused;             /* a bit for each free slice; blocks turned away */
static uint32_t g_young;                       /* one for each begun since vm_jit_evict_coldest */
static volatile uint16_t g_heat[MAX_SLICES];   /* how often vm_jit_break found it running, of late */
uint32_t vm_jit_refused(void) { return g_refused; }
static void found_in(uint32_t at) {            /* an offset in the buffer */
    if (at < g_slice[0]) return;
    const uint32_t i = (at - g_slice[0]) / g_span;
    g_heat[i < g_slices ? i : g_slices - 1u]++;
}
/* Each linked exit, so evicting the slice it goes to can put it back (the
 * BL to g_link it was): where it is and where it goes, in halfwords from
 * the buffer's start, which reach 128 KB. */
typedef struct {
    uint16_t exit, to;
} Link;
#define MAX_BUF 0x20000u
#define MAX_LINKS 2048u
static Link     g_links[MAX_LINKS];
static uint32_t g_nlinks;
static VmJitTarget g_targets[VM_JIT_TARGETS];

VmJitTarget *vm_jit_targets(void) { return g_targets; }
void vm_jit_targets_clear(void) {              /* PC 1: no JALR's target (it clears bit 0), so no match */
    for (uint32_t i = 0; i < VM_JIT_TARGETS; i++) { g_targets[i].pc = 1; g_targets[i].code = 0; }
}
void vm_jit_target(uint32_t pc, VmJitBlockFn to) {
    VmJitTarget *t = &g_targets[(pc >> 1) & (VM_JIT_TARGETS - 1u)];
    t->pc   = pc;
    t->code = (uintptr_t)to | 1u;              /* Thumb */
}

static void emit_ret(void);

/* New code, or an exit changed, from p to end: before it runs. In cached RAM (on
 * a Cortex-M7, any but the TCMs) it's written back from the data cache, and
 * what the instruction cache had there goes. */
static int g_cached;
static void code_written(const void *p, const void *end) {
#if defined(__thumb2__)
#  if __ARM_ARCH_7EM__
    if (g_cached) {
        const uint32_t first = (uint32_t)(uintptr_t)p & ~31u, last = (uint32_t)(uintptr_t)end;
        __asm__ volatile("dsb" ::: "memory");
        for (uint32_t a = first; a < last; a += 32u) *(volatile uint32_t *)0xE000EF64u = a;    /* DCCMVAU */
        __asm__ volatile("dsb" ::: "memory");
        for (uint32_t a = first; a < last; a += 32u) *(volatile uint32_t *)0xE000EF58u = a;    /* ICIMVAU */
    }
#  endif
    __asm__ volatile("dsb\n\tisb" ::: "memory");
#else
    (void)g_cached;
#endif
    (void)p; (void)end;
}

void vm_jit_set_code_buffer(void *buf, uint32_t size) {
    g_buf  = (uint8_t *)buf;
    if (size > MAX_BUF) size = MAX_BUF;
    g_size = buf ? size & ~3u : 0;
    g_used = 0;
    g_nlinks = 0;
    const uint32_t at = (uint32_t)(uintptr_t)buf;
    g_cached = at >= 0x00010000u && (at < 0x20000000u || at >= 0x20020000u);
    if (g_buf) emit_ret();
    vm_jit_targets_clear();
    vm_code_changed();                         /* the blocks pointing at the old code go too */
}

uint32_t vm_jit_room(void) { return g_buf ? g_slice[g_cur + 1] - g_used : 0; }
int      vm_jit_enabled(void) { return g_buf != NULL; }
void     vm_jit_reset(void) { if (g_buf) emit_ret(); g_epoch++; vm_jit_targets_clear(); g_nlinks = 0; }
uint32_t vm_jit_epoch(void) { return g_epoch; }

/* ---- The emitter: halfwords into the buffer ---- */

typedef struct {
    uint16_t *p, *end;
    int       ok;                              /* 0 once it ran out of room */
} Em;

static void h16(Em *e, uint32_t v) {
    if (e->p < e->end) *e->p++ = (uint16_t)v;
    else e->ok = 0;
}
static void h32(Em *e, uint32_t hw1, uint32_t hw2) { h16(e, hw1); h16(e, hw2); }

enum { R0 = 0, R1, R2, R3, R4, R12 = 12 };
enum { XB = R0, CNT = R1, SP = 13 };          /* the guest's registers, the count, the stack */
enum { C_EQ = 0, C_NE = 1, C_HS = 2, C_LO = 3, C_MI = 4, C_VS = 6, C_HI = 8, C_LS = 9, C_GE = 10, C_LT = 11,
       C_GT = 12, C_LE = 13 };
enum { SH_LSL = 0, SH_LSR = 1, SH_ASR = 2, SH_ROR = 3 };
#define XOFF(r) (4u * (r))                     /* a guest register's offset from r0 */
#define XF      ((uint32_t)(offsetof(VmCpu, fregs) - offsetof(VmCpu, regs)))
#define FOFF(r) (XF + 8u * (r))                /* a float register's */
#define XFCSR   ((uint32_t)(offsetof(VmCpu, fcsr) - offsetof(VmCpu, regs)))
_Static_assert(offsetof(VmCpu, fregs) - offsetof(VmCpu, regs) + 8 * 31 <= 1020, "VLDR's reach");

/* LDR / STR Rt, [Rn, #imm]: 16 bits where they reach (low registers, a
 * word offset up to 124, or 1020 from sp), else LDR.W / STR.W (T3) */
static void ldst_imm(Em *e, uint32_t t1, uint32_t t2, uint32_t t3, int rt, int rn, uint32_t off) {
    if (rt < 8 && !(off & 3u) && rn < 8 && off <= 124u) h16(e, t1 | ((off >> 2) << 6) | ((uint32_t)rn << 3) | (uint32_t)rt);
    else if (rt < 8 && !(off & 3u) && rn == 13 && off <= 1020u) h16(e, t2 | ((uint32_t)rt << 8) | (off >> 2));
    else h32(e, t3 | (uint32_t)rn, ((uint32_t)rt << 12) | off);
}
static void ldr_imm(Em *e, int rt, int rn, uint32_t off) { ldst_imm(e, 0x6800u, 0x9800u, 0xF8D0u, rt, rn, off); }
static void str_imm(Em *e, int rt, int rn, uint32_t off) { ldst_imm(e, 0x6000u, 0x9000u, 0xF8C0u, rt, rn, off); }

/* MOVW / MOVT Rd, #imm16 (T3, T1) */
static void mov16(Em *e, uint32_t base, int rd, uint32_t v) {
    h32(e, base | (((v >> 11) & 1u) << 10) | ((v >> 12) & 0xFu),
        (((v >> 8) & 7u) << 12) | ((uint32_t)rd << 8) | (v & 0xFFu));
}
/* (MOVS, 16 bits, for a low register and a byte: it sets the flags,
 * which nothing keeps across an operation) */
static void mov32(Em *e, int rd, uint32_t v) {
    if (rd < 8 && v < 256u) { h16(e, 0x2000u | ((uint32_t)rd << 8) | v); return; }
    mov16(e, 0xF240u, rd, v & 0xFFFFu);                 /* MOVW */
    if (v >> 16) mov16(e, 0xF2C0u, rd, v >> 16);        /* MOVT */
}

/* ADDW / SUBW Rd, Rn, #imm12 (T4) */
static void addsubw(Em *e, uint32_t base, int rd, int rn, uint32_t v) {
    h32(e, base | (((v >> 11) & 1u) << 10) | rn, (((v >> 8) & 7u) << 12) | ((uint32_t)rd << 8) | (v & 0xFFu));
}
/* MOV Rd, Rm (T1, any registers) */
static void mov_reg(Em *e, int rd, int rm) {
    h16(e, 0x4600u | ((uint32_t)(rd >> 3) << 7) | ((uint32_t)rm << 3) | (rd & 7));
}
/* Rd = Rn + imm, imm within ±4095 (an ADDI's is 12 bits, signed);
 * ADDS / SUBS, 16 bits, where they reach (they set the flags) */
static void add_imm(Em *e, int rd, int rn, int32_t imm) {
    const uint32_t m = (uint32_t)(imm < 0 ? -imm : imm);
    if (imm && rd < 8 && rn < 8 && m < 8u)           h16(e, (imm > 0 ? 0x1C00u : 0x1E00u) | (m << 6) | ((uint32_t)rn << 3) | (uint32_t)rd);
    else if (imm && rd < 8 && rd == rn && m < 256u)  h16(e, (imm > 0 ? 0x3000u : 0x3800u) | ((uint32_t)rd << 8) | m);
    else if (imm > 0) addsubw(e, 0xF200u, rd, rn, (uint32_t)imm);
    else if (imm < 0) addsubw(e, 0xF2A0u, rd, rn, (uint32_t)-imm);
    else if (rd != rn) mov_reg(e, rd, rn);
}

/* Data processing, register, with an immediate shift (T2/T3):
 * AND EA00, ORR EA40, EOR EA80, ADD EB00, SUB EBA0. */
enum { DP_AND = 0xEA00, DP_ORR = 0xEA40, DP_EOR = 0xEA80, DP_ADD = 0xEB00, DP_SUB = 0xEBA0 };
static void dp_reg(Em *e, uint32_t op, int rd, int rn, int rm, int type, uint32_t amt) {
    h32(e, op | (uint32_t)rn,
        (((amt >> 2) & 7u) << 12) | ((uint32_t)rd << 8) | ((amt & 3u) << 6) | ((uint32_t)type << 4) | (uint32_t)rm);
}
/* LSL/LSR/ASR Rd, Rm, #amt, 1..31: MOV.W with a shift (ORR, Rn = 1111) */
static void shift_imm(Em *e, int rd, int rm, int type, uint32_t amt) { dp_reg(e, DP_ORR, rd, 15, rm, type, amt); }
/* LSL/LSR/ASR.W Rd, Rn, Rm (T2): FA00, FA20, FA40 */
static void shift_reg(Em *e, int type, int rd, int rn, int rm) {
    h32(e, 0xFA00u | ((uint32_t)type << 5) | (uint32_t)rn, 0xF000u | ((uint32_t)rd << 8) | (uint32_t)rm);
}
/* CMP.W Rn, Rm, <shift> #amt (T3) */
static void cmp_shift(Em *e, int rn, int rm, int type, uint32_t amt) {
    h32(e, 0xEBB0u | (uint32_t)rn, (((amt >> 2) & 7u) << 12) | 0x0F00u | ((amt & 3u) << 6) | ((uint32_t)type << 4) | (uint32_t)rm);
}
/* CMP Rn, Rm: T1 for two low registers, else T2 (both 16 bits) */
static void cmp_reg(Em *e, int rn, int rm) {
    if (rn < 8 && rm < 8) h16(e, 0x4280u | ((uint32_t)rm << 3) | (uint32_t)rn);
    else h16(e, 0x4500u | ((uint32_t)(rn >> 3) << 7) | ((uint32_t)rm << 3) | ((uint32_t)rn & 7u));
}
/* TST / AND / BIC with an immediate below 256 (T1, no rotation) */
static void tst_imm8(Em *e, int rn, uint32_t v) { h32(e, 0xF010u | (uint32_t)rn, 0x0F00u | v); }
static void and_imm8(Em *e, int rd, int rn, uint32_t v) { h32(e, 0xF000u | (uint32_t)rn, ((uint32_t)rd << 8) | v); }
static void bic_imm8(Em *e, int rd, int rn, uint32_t v) { h32(e, 0xF020u | (uint32_t)rn, ((uint32_t)rd << 8) | v); }
/* ORR, EOR and RSB (v - Rn) with one */
static void orr_imm8(Em *e, int rd, int rn, uint32_t v) { h32(e, 0xF040u | (uint32_t)rn, ((uint32_t)rd << 8) | v); }
static void eor_imm8(Em *e, int rd, int rn, uint32_t v) { h32(e, 0xF080u | (uint32_t)rn, ((uint32_t)rd << 8) | v); }
static void rsb_imm8(Em *e, int rd, int rn, uint32_t v) { h32(e, 0xF1C0u | (uint32_t)rn, ((uint32_t)rd << 8) | v); }
/* EOR Rd, Rn, #0x80000000 */
static void flip_top(Em *e, int rd, int rn) { h32(e, 0xF080u | (uint32_t)rn, 0x4000u | ((uint32_t)rd << 8)); }
/* MOV.W Rd, #imm8 (T2, flags untouched) */
static void movi8(Em *e, int rd, uint32_t v) { h32(e, 0xF04Fu, ((uint32_t)rd << 8) | v); }
/* UBFX Rd, Rn, #lsb, #width */
static void ubfx(Em *e, int rd, int rn, uint32_t lsb, uint32_t width) {
    h32(e, 0xF3C0u | (uint32_t)rn, (((lsb >> 2) & 7u) << 12) | ((uint32_t)rd << 8) | ((lsb & 3u) << 6) | (width - 1u));
}
/* IT <c>, for one instruction */
static void it1(Em *e, int c) { h16(e, 0xBF08u | ((uint32_t)c << 4)); }
/* MUL, SMULL, UMULL */
static void mul(Em *e, int rd, int rn, int rm) { h32(e, 0xFB00u | (uint32_t)rn, 0xF000u | ((uint32_t)rd << 8) | (uint32_t)rm); }
static void mull(Em *e, uint32_t base, int lo, int hi, int rn, int rm) {
    h32(e, base | (uint32_t)rn, ((uint32_t)lo << 12) | ((uint32_t)hi << 8) | (uint32_t)rm);
}
/* Loads and stores, register offset (T2): Rt, [Rn, Rm] */
enum { M_LDR = 0xF850, M_LDRB = 0xF810, M_LDRH = 0xF830, M_LDRSB = 0xF910, M_LDRSH = 0xF930,
       M_STR = 0xF840, M_STRB = 0xF800, M_STRH = 0xF820 };
static void mem_reg(Em *e, uint32_t op, int rt, int rn, int rm) {
    h32(e, op | (uint32_t)rn, ((uint32_t)rt << 12) | (uint32_t)rm);
}
/* CMP Rn, #imm8 (T1, or T2) */
static void cmp_imm8(Em *e, int rn, uint32_t v) {
    if (rn < 8) h16(e, 0x2800u | ((uint32_t)rn << 8) | v);
    else h32(e, 0xF1B0u | (uint32_t)rn, 0x0F00u | v);
}
/* LDRD / STRD Rt, Rt2, [Rn, #imm], imm a multiple of 4 up to 1020 */
static void ldrd(Em *e, int rt, int rt2, int rn, uint32_t off) {
    h32(e, 0xE9D0u | (uint32_t)rn, ((uint32_t)rt << 12) | ((uint32_t)rt2 << 8) | (off >> 2));
}
static void strd(Em *e, int rt, int rt2, int rn, uint32_t off) {
    h32(e, 0xE9C0u | (uint32_t)rn, ((uint32_t)rt << 12) | ((uint32_t)rt2 << 8) | (off >> 2));
}
/* BFI Rd, Rn, #31, #1: Rn's bit 0 into Rd's sign */
static void bfi_sign(Em *e, int rd, int rn) { h32(e, 0xF360u | (uint32_t)rn, 0x70C0u | ((uint32_t)rd << 8) | 31u); }
/* MVN.W Rd, Rm */
static void mvn(Em *e, int rd, int rm) { h32(e, 0xEA6Fu, ((uint32_t)rd << 8) | (uint32_t)rm); }
/* The VFP, in double (P_D: d0, d1, d2...) or single precision (P_S: the
 * same numbers are s0, s2, s4...): VLDR / VSTR, [Rn, #imm] */
enum { P_S = 0x0A00, P_D = 0x0B00 };
static void vldr_p(Em *e, uint32_t p, int r, int rn, uint32_t off) { h32(e, 0xED90u | (uint32_t)rn, ((uint32_t)r << 12) | p | (off >> 2)); }
static void vstr_p(Em *e, uint32_t p, int r, int rn, uint32_t off) { h32(e, 0xED80u | (uint32_t)rn, ((uint32_t)r << 12) | p | (off >> 2)); }
static void vldr(Em *e, int dd, int rn, uint32_t off) { vldr_p(e, P_D, dd, rn, off); }
static void vstr(Em *e, int dd, int rn, uint32_t off) { vstr_p(e, P_D, dd, rn, off); }
/* VADD EE30, VSUB EE30+40, VMUL EE20, VDIV EE80; VFMA EEA0, VFMS EEA0+40,
 * VFNMA EE90+40, VFNMS EE90 (Dd, Dn, Dm, or Sd, Sn, Sm) */
static void vop_p(Em *e, uint32_t p, uint32_t hw1, uint32_t bit6, int rd, int rn, int rm) {
    h32(e, hw1 | (uint32_t)rn, ((uint32_t)rd << 12) | p | bit6 | (uint32_t)rm);
}
static void vop(Em *e, uint32_t hw1, uint32_t bit6, int dd, int dn, int dm) { vop_p(e, P_D, hw1, bit6, dd, dn, dm); }
/* VMOV Rt, S(2n) */
static void vmov_rs(Em *e, int rt, int sn) { h32(e, 0xEE10u | (uint32_t)sn, ((uint32_t)rt << 12) | 0x0A10u); }
/* CMN.W Rn, #imm8; MVN.W Rd, #0 (all ones) */
static void cmn_imm8(Em *e, int rn, uint32_t v) { h32(e, 0xF110u | (uint32_t)rn, 0x0F00u | v); }
static void ones(Em *e, int rd) { h32(e, 0xF06Fu, (uint32_t)rd << 8); }
/* VMOV Rt, Rt2, Dm */
static void vmov_rrd(Em *e, int rt, int rt2, int dm) { h32(e, 0xEC50u | (uint32_t)rt2, ((uint32_t)rt << 12) | 0x0B10u | (uint32_t)dm); }
/* VMOV S0, Rt; VCVT.F64 (or F32).S32 / .U32 Dd (or S2n), S0 */
static void vmov_s0(Em *e, int rt) { h32(e, 0xEE00u, ((uint32_t)rt << 12) | 0x0A10u); }
static void vcvt_from_s0_p(Em *e, uint32_t p, int rd, int is_signed) {
    h32(e, 0xEEB8u, ((uint32_t)rd << 12) | p | 0x40u | (is_signed ? 0x80u : 0u));
}
static void vcvt_from_s0(Em *e, int dd, int is_signed) { vcvt_from_s0_p(e, P_D, dd, is_signed); }
/* VCMP / VCMPE, then the flags to the APSR (VMRS) */
static void vcmp_p(Em *e, uint32_t p, int rd, int rm, int signal) {
    h32(e, 0xEEB4u, ((uint32_t)rd << 12) | p | 0x40u | (signal ? 0x80u : 0u) | (uint32_t)rm);
    h32(e, 0xEEF1u, 0xFA10u);
}
static void vcmp(Em *e, int dd, int dm, int signal) { vcmp_p(e, P_D, dd, dm, signal); }

/* B<c>.W (T3), to be patched: room for it now. NULL if there wasn't any
 * (the translation fails then): patching that writes nothing, where
 * there's other code, or nothing at all. */
static uint16_t *bcond_later(Em *e) { uint16_t *at = e->p; h32(e, 0, 0); return e->ok ? at : NULL; }
static void bcond_patch(uint16_t *at, int c, const uint16_t *to) {
    if (!at) return;
    int32_t off = (int32_t)((const uint8_t *)to - ((const uint8_t *)at + 4));
    uint32_t u = (uint32_t)off;
    at[0] = (uint16_t)(0xF000u | (((u >> 20) & 1u) << 10) | ((uint32_t)c << 6) | ((u >> 12) & 0x3Fu));
    at[1] = (uint16_t)(0x8000u | (((u >> 18) & 1u) << 13) | (((u >> 19) & 1u) << 11) | ((u >> 1) & 0x7FFu));
}

/* B.W (T4) at `at`, to dst */
static void bw_encode(uint16_t *at, uintptr_t dst) {
    int32_t  off = (int32_t)(dst - ((uintptr_t)at + 4u));
    uint32_t u = (uint32_t)off, sgn = (u >> 31) & 1u;
    uint32_t j1 = (~((u >> 23) & 1u) ^ sgn) & 1u, j2 = (~((u >> 22) & 1u) ^ sgn) & 1u;
    at[0] = (uint16_t)(0xF000u | (sgn << 10) | ((u >> 12) & 0x3FFu));
    at[1] = (uint16_t)(0x9000u | (j1 << 13) | (j2 << 11) | ((u >> 1) & 0x7FFu));
}

/* The buffer starts with what every block shares. The entry: the
 * interpreter calls it (vm_jit_run) with a block's code in r2; it saves
 * registers and the context, loads the data region and the count for the
 * run, and goes to the block. Three ways back to the interpreter, each
 * reached by a BL, whose return address says where from: a linkable exit
 * (the guest PC in the word after it; its BL's address returned too), and
 * a stop (STEP) and out of time (NEXT), described by the data before the
 * BL, which vm_jit_run reads (stopped, below): they're rare, and the code
 * to do what they say would be a quarter of all of it. A stop leaves the
 * registers r4-r9 in the context for that. And the return they all end
 * at: the count left and the flops done (at [sp, #4] while the code runs)
 * back in the context, r0 the PC (or that return address), r1 what to do
 * (VM_JIT_*), from r2 and r3, and the registers saved back. */
#define LEFT  ((uint32_t)offsetof(VmJitCtx, left))
#define FLOPS ((uint32_t)offsetof(VmJitCtx, flops))
#define HOST  ((uint32_t)offsetof(VmJitCtx, host))
_Static_assert(offsetof(VmJitCtx, host) < 256, "an ADD's immediate");
#define RBASE 10                               /* the data region's base */
#define RLIM  11                               /* and its writable length less 8 (VmJitRegion's fast) */
#define DATA_R ((uint32_t)(offsetof(VmJitCtx, r) + 2u * sizeof(VmJitRegion)))
static uint16_t *g_enter, *g_step, *g_next, *g_link, *g_ret;
static void emit_checks(void);
static void emit_ret(void) {
    uint16_t *h = (uint16_t *)g_buf;
    g_enter = h;                               /* (x, ctx, code) */
    h[0]  = 0x2300u;                           /* MOVS r3, #0: no flops yet */
    h[1]  = 0xE92Du; h[2] = 0x4FFAu;           /* PUSH.W {r1, r3, r4-r11, lr}: the context at [sp], the flops at [sp, #4] */
    h[3]  = 0xF8D1u; h[4] = (uint16_t)((RBASE << 12) | (DATA_R + offsetof(VmJitRegion, base)));   /* LDR.W r10, [r1, #] */
    h[5]  = 0xF8D1u; h[6] = (uint16_t)((RLIM << 12) | (DATA_R + offsetof(VmJitRegion, fast)));    /* LDR.W r11, [r1, #] */
    h[7]  = 0xF8D1u; h[8] = (uint16_t)(0x1000u | LEFT);    /* LDR.W r1, [r1, #left] */
    h[9]  = 0x4710u;                           /* BX r2 */
    g_step = &h[10];
    h[10] = 0xF8DDu; h[11] = 0xC000u;          /* LDR.W r12, [sp]: the context */
    h[12] = 0xF10Cu; h[13] = (uint16_t)(0x0C00u | HOST);   /* ADD.W r12, r12, #host */
    h[14] = 0xE88Cu; h[15] = 0x03F0u;          /* STMIA.W r12, {r4-r9} */
    h[16] = 0x4672u;                           /* MOV r2, lr */
    h[17] = 0x2300u | VM_JIT_STEP;             /* MOVS r3, #VM_JIT_STEP */
    h[18] = 0xE006u;                           /* B.N the return */
    g_next = &h[19];
    h[19] = 0x4672u;                           /* MOV r2, lr */
    h[20] = 0x2300u | VM_JIT_NEXT;             /* MOVS r3, #VM_JIT_NEXT */
    h[21] = 0xE003u;                           /* B.N the return */
    g_link = &h[22];
    h[22] = 0xF85Eu; h[23] = 0x2C01u;          /* LDR.W r2, [lr, #-1]: the PC after the BL */
    h[24] = 0xF1AEu; h[25] = 0x0305u;          /* SUB.W r3, lr, #5: the BL's address */
    g_ret = &h[26];                            /* the return */
    h[26] = 0xF85Du; h[27] = 0xCB04u;          /* LDR.W r12, [sp], #4: the context */
    h[28] = 0xF8CCu; h[29] = (uint16_t)(0x1000u | LEFT);   /* STR.W r1, [r12, #left] */
    h[30] = 0xF85Du; h[31] = 0xEB04u;          /* LDR.W lr, [sp], #4: the flops */
    h[32] = 0xF8DCu; h[33] = (uint16_t)(0x1000u | FLOPS);  /* LDR.W r1, [r12, #flops] */
    h[34] = 0x4471u;                           /* ADD r1, lr */
    h[35] = 0xF8CCu; h[36] = (uint16_t)(0x1000u | FLOPS);  /* STR.W r1, [r12, #flops] */
    h[37] = 0x4610u;                           /* MOV r0, r2 */
    h[38] = 0x4619u;                           /* MOV r1, r3 */
    h[39] = 0xE8BDu; h[40] = 0x8FF0u;          /* POP.W {r4-r11, pc} */
    g_used = 84;
    emit_checks();
    const uint32_t room = g_size - g_used;
    g_slices = room / SLICE;
    if (g_slices > MAX_SLICES - 1u) g_slices = MAX_SLICES - 1u;
    g_span = SLICE;
    if (g_slices < 4u) { g_slices = 4; g_span = (room / 4u) & ~3u; }
    for (uint32_t i = 0; i < g_slices; i++) g_slice[i] = g_used + i * g_span;
    g_slice[g_slices] = g_size;
    g_cur = 0;
    g_free = ((1u << g_slices) - 1u) & ~1u;
    g_young = 1u;
    for (uint32_t i = 0; i < MAX_SLICES; i++) g_heat[i] = 0;
    code_written(g_buf, g_buf + g_used);
}
static void b_ret(Em *e) {
    uint16_t *at = e->p;
    h32(e, 0, 0);
    if (e->ok) bw_encode(at, (uintptr_t)g_ret);
}
static void bl_encode(uint16_t *at, uintptr_t dst) {
    bw_encode(at, dst);
    at[1] |= 0x4000u;                          /* BL: B.W's encoding with bit 14 */
}
static void bl(Em *e, const uint16_t *to) {
    uint16_t *at = e->p;
    h32(e, 0, 0);
    if (e->ok) bl_encode(at, (uintptr_t)to);
}
static void word(Em *e, uint32_t v) { h32(e, v & 0xFFFFu, v >> 16); }

/* What the data before a BL to g_step or g_next says. A block has, once:
 *   a word: its PC
 *   a word: the guest register in each of r4-r9 (5 bits each, 0: none),
 *           bit 31 if it has flops, and bit 30 if r9 counts a loop's
 *   ADDS r1, #n; BL g_next: out of time
 * and each instruction that can stop, right before the BL there (the
 * stop's own, or its access's to the shared check, which goes on to
 * g_step if it says no, the return address as it was):
 *   a halfword, if the block has flops: those not done yet
 *   a halfword: its PC, in halfwords from the block's (signed)
 *   a word: [5:0] the instructions not run, less 1; [11:6] which of r4-r9
 *           have been written; [31:12] the way back to the block's words,
 *           in halfwords from this one */
#define STOP_FLOPS (1u << 31)
#define STOP_FLOPS_R (1u << 30)                /* and the loop's so far are in r9 */
#define FLOPS_R 9
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
uint32_t vm_jit_stopped(uintptr_t lr, uint32_t what, uint32_t *x, VmJitCtx *ctx) {
    const uint8_t *const at = (const uint8_t *)(lr & ~(uintptr_t)1) - 4;   /* the BL */
    if (what == VM_JIT_NEXT) return rd32(at - 10);
    const uint32_t d = rd32(at - 4);
    const uint8_t *const b = at - 4 - 2u * (d >> 12);
    const uint32_t map = rd32(b + 4);
    int16_t off;
    memcpy(&off, at - 6, 2);
    ctx->left += (int32_t)(d & 63u) + 1;
    if (map & STOP_FLOPS) { uint16_t f; memcpy(&f, at - 8, 2); ctx->flops -= f; }
    if (map & STOP_FLOPS_R) ctx->flops += ctx->host[FLOPS_R - 4];
    for (uint32_t i = 0; i < 6; i++)
        if ((d >> (6u + i)) & 1u) x[(map >> (5u * i)) & 31u] = ctx->host[i];
    return rd32(b) + 2u * (uint32_t)(int32_t)off;
}

/* The run an interrupt handler may cut short, and what it took from it. */
static VmJitCtx *volatile g_running;
static volatile int32_t   g_taken;
static volatile int       g_broken;            /* and the next run too, if there was none */

void vm_jit_break(uint32_t *r1, uint32_t pc) {
    const uint32_t at = pc - (uint32_t)(uintptr_t)g_buf;
    g_broken = 1;
    if (!g_running || !g_buf) return;
    if (at < g_size) {
        /* In a block, a check it called, or about to go to the first (the BX
         * at the end of g_enter): r1 is the count. */
        if (at >= (uint32_t)(uintptr_t)((uint8_t *)(g_ret + 15) - g_buf) || at == 18u) {
            g_taken += (int32_t)*r1;
            *r1 = 0;
            found_in(at);
            return;
        }
        if (at > 18u) return;                  /* in a shared return: it's over already */
    }
    g_taken += g_running->left;                /* on its way in: the count is still there */
    g_running->left = 0;
}

void vm_jit_unbreak(void) { g_broken = 0; }

int32_t vm_jit_taken(void) {
    const int32_t n = g_taken;                 /* nothing is running: nobody adds to it */
    g_taken = 0;
    return n;
}

uint64_t vm_jit_run(VmJitBlockFn block, uint32_t *x, VmJitCtx *ctx) {
    typedef uint64_t (*Enter)(uint32_t *, VmJitCtx *, VmJitBlockFn);
    g_running = ctx;
    __asm__ volatile("" ::: "memory");
    if (g_broken) {                            /* since the caller looked: it leaves at once */
#if defined(__thumb2__)
        __asm__ volatile("cpsid i" ::: "memory");
#endif
        g_taken += ctx->left;
        ctx->left = 0;
#if defined(__thumb2__)
        __asm__ volatile("cpsie i" ::: "memory");
#endif
    }
    const uint64_t r = ((Enter)((uintptr_t)g_enter | 1u))(x, ctx, block);
    g_running = NULL;
    __asm__ volatile("" ::: "memory");
    const uint32_t what = (uint32_t)(r >> 32);
    if (what != VM_JIT_STEP && what != VM_JIT_NEXT) return r;
    return ((uint64_t)what << 32) | vm_jit_stopped((uint32_t)r, what, x, ctx);
}

void vm_jit_link(uint32_t exit, VmJitBlockFn to) {
    uintptr_t at = (uintptr_t)exit, dst = (uintptr_t)to & ~(uintptr_t)1;
    if (!g_buf || at < (uintptr_t)(g_buf + g_slice[0]) || at + 4u > (uintptr_t)(g_buf + g_size) || (at & 1u)) return;
    if (g_nlinks == MAX_LINKS) return;         /* no room to undo it: left as it is, to the interpreter */
    Link *l = &g_links[g_nlinks++];
    l->exit = (uint16_t)((at - (uintptr_t)g_buf) >> 1);
    l->to   = (uint16_t)((dst - (uintptr_t)g_buf) >> 1);
    bw_encode((uint16_t *)at, dst);
    code_written((const void *)at, (const void *)(at + 4u));
}

int vm_jit_next_slice(void) {
    if (!g_free) { g_refused++; return 0; }
    g_cur = (uint32_t)__builtin_ctz(g_free);
    g_free &= g_free - 1u;
    g_young |= 1u << g_cur;
    g_used = g_slice[g_cur];
    return 1;
}

/* Forgets what's in slice i: the exits elsewhere linked into it go back to
 * returning to the interpreter, the links from it are forgotten, and so are
 * the jump table's entries into it. Its range in *lo, *hi: the caller forgets
 * the blocks whose code it was. */
static void evict(uint32_t s, uintptr_t *lo, uintptr_t *hi) {
    const uint32_t a = (uint32_t)(uintptr_t)(g_buf + g_slice[s]);
    const uint32_t b = (uint32_t)(uintptr_t)(g_buf + g_slice[s + 1]);
    const uint32_t ha = g_slice[s] >> 1, hb = g_slice[s + 1] >> 1;
    uint32_t j = 0;
    for (uint32_t i = 0; i < g_nlinks; i++) {
        Link *l = &g_links[i];
        const int from_it = l->exit >= ha && l->exit < hb, to_it = l->to >= ha && l->to < hb;
        if (to_it && !from_it) {               /* an exit elsewhere: as it was */
            uint16_t *const exit = (uint16_t *)g_buf + l->exit;
            bl_encode(exit, (uintptr_t)g_link);
            code_written(exit, exit + 2);
        }
        if (!from_it && !to_it) g_links[j++] = *l;
    }
    g_nlinks = j;
    for (uint32_t i = 0; i < VM_JIT_TARGETS; i++)
        if (g_targets[i].code >= a && g_targets[i].code < b) { g_targets[i].pc = 1; g_targets[i].code = 0; }
    g_epoch++;                                 /* a link the interpreter had in mind may be into it */
    if (s == g_cur) g_used = g_slice[s];       /* it goes on being filled, from its start */
    else g_free |= 1u << s;
    *lo = a;
    *hi = b;
}

int vm_jit_evict_coldest(int wanted, uintptr_t *lo, uintptr_t *hi) {
    static uint32_t next;                      /* in turn, if there are several */
    uint32_t all = 0, best = MAX_SLICES;
    for (uint32_t i = 0; i < g_slices; i++) all += g_heat[i];
    for (uint32_t k = 0; wanted && g_buf && k < g_slices; k++) {
        const uint32_t i = (next + k) % g_slices;
        if (((g_free | g_young) >> i & 1u) || g_heat[i] > all / 100u) continue;
        if (best == MAX_SLICES || g_heat[i] < g_heat[best]) best = i;
    }
    g_young = 0;
    for (uint32_t i = 0; i < g_slices; i++) g_heat[i] = (uint16_t)(g_heat[i] / 2u);
    if (best == MAX_SLICES) return 0;
    evict(best, lo, hi);
    g_heat[best] = 0;
    next = best + 1u;
    return 1;
}

/* ---- The register map: each block's own ----
 * The guest registers a block uses most (twice or more), up to six, live
 * in r4-r9 while it runs. One it reads before writing is loaded where
 * it's first read; each exit stores those written before it. A loop, a
 * block that ends by going back to its own start, loads them all as it's
 * entered and keeps them there from one turn to the next, so its exits
 * store every one it writes. So nothing stays in a register across blocks
 * or outside the translated code: VmCpu's regs are the guest's state
 * there, as for the interpreter. */

static const uint8_t k_hosts[6] = { 4, 5, 6, 7, 8, 9 };          /* r10, r11: the data region's; lr: the checks' calls */

typedef struct {
    int8_t   host[33];                         /* the host register a guest one is in, or -1 */
    uint32_t written;                          /* the mapped ones written so far: what an exit stores */
    uint32_t loaded;                           /* and those holding their value: read or written so far */
} Map;

static void flush(Em *e, const Map *m, uint32_t mask) {
    for (int g = 1; g < 32; g++)
        if ((mask >> g) & 1u) str_imm(e, m->host[g], XB, XOFF(g));
}
/* A guest register's value: its host register, or loaded into scratch */
static int rsrc(Em *e, const Map *m, int g, int scratch) {
    if (g == 0) { movi8(e, scratch, 0); return scratch; }
    if (m->host[g] >= 0) return m->host[g];
    ldr_imm(e, scratch, XB, XOFF(g));
    return scratch;
}
/* Where to compute a guest register's new value; rwb stores it if it's
 * not mapped (32, x0's, goes nowhere) */
static int rdst(const Map *m, int g, int scratch) {
    return (g > 0 && g < 32 && m->host[g] >= 0) ? m->host[g] : scratch;
}
static void rwb(Em *e, Map *m, int g, int h) {
    if (g <= 0 || g >= 32) return;
    if (m->host[g] >= 0) { m->written |= 1u << g; m->loaded |= 1u << g; }
    else str_imm(e, h, XB, XOFF(g));
}

/* One guest register to another (rs may be x0) */
static void move(Em *e, Map *m, int rd, int rs) {
    if (rd >= 32) return;                      /* x0's: nowhere */
    int r = rdst(m, rd, R2);
    if (rs == 0)                  mov32(e, r, 0);
    else if (m->host[rs] < 0)     ldr_imm(e, r, XB, XOFF(rs));
    else if (m->host[rd] < 0)     r = m->host[rs];
    else if (r != m->host[rs])    mov_reg(e, r, m->host[rs]);
    rwb(e, m, rd, r);
}

/* The mapped registers of a mask into theirs, if they aren't there yet */
static void fill(Em *e, Map *m, uint32_t mask) {
    for (int g = 1; g < 32; g++)
        if (((mask & ~m->loaded) >> g) & 1u && m->host[g] >= 0) {
            ldr_imm(e, m->host[g], XB, XOFF(g));
            m->loaded |= 1u << g;
        }
}

/* Returns to the interpreter with the mapped registers it wrote stored */
static void exit_stop(Em *e, const Map *m, uint32_t mask, uint32_t pc) {
    flush(e, m, mask);
    mov32(e, R2, pc);
    h16(e, 0x2300u | VM_JIT_STOP);             /* MOVS r3, #VM_JIT_STOP */
    b_ret(e);
}
/* An exit to a known PC, linkable: until vm_jit_link writes a B.W over
 * its BL (past the stores), it returns the PC and the BL's address. */
static void exit_link(Em *e, const Map *m, uint32_t mask, uint32_t pc) {
    flush(e, m, mask);
    bl(e, g_link);
    word(e, pc);
}

/* ---- The translator ---- */

/* rm: round to nearest even, or frm's (the block checks frm is that) */
static int rne(uint32_t imm) { return (imm & 7u) == 0u || (imm & 7u) == 7u; }
static int dyn(const Decoded *d) {
    return ((d->op >= DOP_FADD_S && d->op <= DOP_FNMADD_D) || d->op == DOP_FCVT_D_W || d->op == DOP_FCVT_S_W) &&
           (d->imm & 7) == 7;
}
static uint32_t flops_of(uint8_t op) {
    return (op >= DOP_FADD_S && op <= DOP_FDIV_D) ? 1u : (op >= DOP_FMADD_S && op <= DOP_FNMADD_D) ? 2u : 0u;
}

int vm_jit_translatable(const Decoded *d) {
    switch (d->op) {
    case DOP_SLOW: case DOP_MULHSU:
    case DOP_DIV: case DOP_DIVU: case DOP_REM: case DOP_REMU:
        return 0;
    case DOP_FLD: case DOP_FSD: case DOP_FSGNJ_D: case DOP_FCMP_D:
    case DOP_FLW: case DOP_FSW: case DOP_FSGNJ_S: case DOP_FCMP_S: case DOP_FMV_X_W: case DOP_FMV_W_X:
        return 1;
    case DOP_FADD_D: case DOP_FSUB_D: case DOP_FMUL_D: case DOP_FDIV_D:
    case DOP_FMADD_D: case DOP_FMSUB_D: case DOP_FNMSUB_D: case DOP_FNMADD_D:
    case DOP_FADD_S: case DOP_FSUB_S: case DOP_FMUL_S: case DOP_FDIV_S:
    case DOP_FMADD_S: case DOP_FMSUB_S: case DOP_FNMSUB_S: case DOP_FNMADD_S:
    case DOP_FCVT_S_W:                         /* may round, above 2^24 */
        return rne((uint32_t)d->imm);
    case DOP_FCVT_D_W:                         /* exact: any valid rm */
        return (d->imm & 7) <= 4 || (d->imm & 7) == 7;
    default:
        return d->op < DOP_END;                /* the integer ones */
    }
}

/* The integer registers an operation reads (a mask) and the one it
 * writes (0 for none): what the register map is chosen from. */
static uint32_t int_reads(const Decoded *d) {
    const uint32_t r1 = 1u << d->rs1, r2 = 1u << d->rs2;
    switch (d->op) {
    case DOP_LUI: case DOP_AUIPC: case DOP_JAL:
        return 0;
    case DOP_ADD: case DOP_SUB: case DOP_SLL: case DOP_SLT: case DOP_SLTU: case DOP_XOR:
    case DOP_SRL: case DOP_SRA: case DOP_OR: case DOP_AND: case DOP_MUL: case DOP_MULH: case DOP_MULHU:
    case DOP_SB: case DOP_SH: case DOP_SW:
    case DOP_BEQ: case DOP_BNE: case DOP_BLT: case DOP_BGE: case DOP_BLTU: case DOP_BGEU:
        return (r1 | r2) & ~1u;
    case DOP_FLD: case DOP_FSD: case DOP_FLW: case DOP_FSW:
    case DOP_FCVT_D_W: case DOP_FCVT_S_W: case DOP_FMV_W_X:
        return r1 & ~1u;
    default:
        return d->op < DOP_END ? r1 & ~1u : 0u;
    }
}
static int int_write(const Decoded *d) {       /* 0 for none */
    if (d->op < DOP_END) {
        if ((d->op >= DOP_SB && d->op <= DOP_BGEU)) return 0;
        return d->rd < 32 ? d->rd : 0;        /* 32: x0's */
    }
    if (d->op == DOP_FCMP_S || d->op == DOP_FCMP_D || d->op == DOP_FMV_X_W) return d->rd;   /* not remapped: 0 is x0 */
    return 0;
}

typedef struct {
    uint16_t *br;                              /* the branch to it */
    uint8_t   cond, k;                         /* on what; the operation it's for */
} Stop;

/* A single in a float register must be NaN-boxed (its high word all
 * ones), or it reads as the canonical NaN: that rare case stops. */
static int unboxed_stop(Em *e, int fr, Stop *stops, int ns) {
    ldr_imm(e, R2, XB, FOFF(fr) + 4u);
    cmn_imm8(e, R2, 1);
    stops[ns].br = bcond_later(e); stops[ns++].cond = C_NE;
    return ns;
}
/* A single into a float register, boxed: its low word from S4, or from a register */
static void box_s4(Em *e, int fr) {
    vstr_p(e, P_S, 2, XB, FOFF(fr));
    ones(e, R2);
    str_imm(e, R2, XB, FOFF(fr) + 4u);
}
static void box_reg(Em *e, int fr, int r) {
    str_imm(e, r, XB, FOFF(fr));
    ones(e, R2);
    str_imm(e, R2, XB, FOFF(fr) + 4u);
}

/* Loads and stores. The fast path, inline: the data region (the stack,
 * the globals, the heap: nearly every access), its base in r10 and its
 * writable length less 8 in r11 for the run. The offset in r12, the
 * address less 0x80000000 (so the general path has the address too); one compare for the bounds and alignment both: the
 * offset rotated right by log2 of the alignment (a misaligned one's low
 * bits go to the top, too big) against r11 shifted as far, so an offset
 * that's aligned and below r11 has room for 8 bytes. A miss (another
 * region, misaligned, near or past the end) branches to the general path,
 * out of line, which checks it as the interpreter does, stops if it must,
 * and comes back. */
typedef struct {
    uint16_t      *br;                         /* the branch here */
    uint16_t      *back;                       /* where it goes on */
    const Decoded *d;
    int8_t         cond;                       /* the fast path's miss, or ALWAYS */
    uint8_t        align;                      /* to check, or 1 */
    uint8_t        reg;                        /* a load's register, the fast path's */
    uint8_t        k;                          /* the operation, for its stops */
} Slow;
#define ALWAYS (-1)

static void mem_fast(Em *e, const Map *m, const Decoded *d, uint32_t n, uint32_t align, Slow *sl) {
    int b = rsrc(e, m, d->rs1, R2);
    if (d->imm) { add_imm(e, R2, b, d->imm); b = R2; }
    (void)n;                                   /* 8 at most: r11 leaves room */
    flip_top(e, R12, b);
    if (align > 1) {
        const uint32_t k = align == 2u ? 1u : 2u;
        shift_imm(e, R3, R12, SH_ROR, k);
        cmp_shift(e, R3, RLIM, SH_LSR, k);
    } else {
        cmp_reg(e, R12, RLIM);
    }
    sl->align = (uint8_t)align;
    sl->br = bcond_later(e); sl->cond = C_HS;
}
/* An address known here, outside the data region (a constant in RODATA,
 * say): only its region's length to check, inline, with r3 the region's
 * base and r12 the offset after it. 0 if it's one for the general path
 * (misaligned, or too far into its region for a MOVW). */
static int mem_const(Em *e, uint32_t addr, uint32_t n, uint32_t align, int store, Stop *stop) {
    const uint32_t off = addr & 0x3FFFFFFFu, reg = (addr >> 30) * (uint32_t)sizeof(VmJitRegion);
    if ((addr & (align - 1u)) || off + n > 0xFFFFu) return 0;
    _Static_assert(offsetof(VmJitRegion, base) + 4 == offsetof(VmJitRegion, len) || sizeof(void *) != 4, "an LDRD's pair");
    ldr_imm(e, R12, SP, 0);                    /* the context */
    ldrd(e, R3, R2, R12, reg + (uint32_t)offsetof(VmJitRegion, base));
    if (store) ldr_imm(e, R2, R12, reg + (uint32_t)offsetof(VmJitRegion, wlen));
    mov32(e, R12, off + n);
    cmp_reg(e, R2, R12);
    stop->br = bcond_later(e); stop->cond = C_LO;
    mov32(e, R12, off);
    return 1;
}
/* And otherwise: to the general path */
static void mem_known(Em *e, uint32_t addr, uint32_t align, Slow *sl) {
    mov32(e, R12, addr ^ 0x80000000u);
    sl->align = (uint8_t)align;
    sl->br = bcond_later(e); sl->cond = ALWAYS;
}

/* The general path: the address (its top bit flipped, in r12) to r3 (its region's base) and
 * r12 (the offset), by a call to the shared check for its size,
 * alignment and kind (emit_checks), which goes to g_step instead of
 * coming back where the interpreter must do it. */
static uint16_t *g_check[4][2][2];             /* [log2 size][alignment checked][store] */
static int log2sz(uint32_t n) { return n == 8 ? 3 : n == 4 ? 2 : n == 2 ? 1 : 0; }

/* The shared checks, after the return at the buffer's start: the address
 * in r12, its top bit flipped; back with r3 the region's base and r12 the offset, or on to
 * g_step (r2 clobbered either way). One for each size, alignment and
 * kind. */
static void emit_checks(void) {
    Em e = { (uint16_t *)(g_buf + g_used), (uint16_t *)(g_buf + g_size), 1 };
    for (int sz = 0; sz < 4; sz++)
        for (int al = 0; al < 2; al++)
            for (int st = 0; st < 2; st++) {
                const uint32_t n = 1u << sz, align = n > 4u ? 4u : n;
                if (al && align == 1u) { g_check[sz][al][st] = g_check[sz][0][st]; continue; }
                g_check[sz][al][st] = e.p;
                uint16_t *misaligned = NULL;
                flip_top(&e, R2, R12);                             /* the address */
                if (al) { tst_imm8(&e, R2, align - 1u); misaligned = bcond_later(&e); }
                shift_imm(&e, R3, R2, SH_LSR, 30);                 /* the region */
                ldr_imm(&e, R12, SP, 0);                           /* the context */
                dp_reg(&e, DP_ADD, R3, R12, R3, SH_LSL, 4);        /* its VmJitRegion */
                ubfx(&e, R12, R2, 0, 30);                          /* the offset */
                ldr_imm(&e, R2, R3, st ? offsetof(VmJitRegion, wlen) : offsetof(VmJitRegion, len));
                h32(&e, 0xF1B0u | R2, (R2 << 8) | n);              /* SUBS.W r2, r2, #n: the last start */
                uint16_t *short_ = bcond_later(&e);                /* shorter than n, or none */
                cmp_reg(&e, R12, R2);
                uint16_t *past = bcond_later(&e);                  /* past the end */
                ldr_imm(&e, R3, R3, offsetof(VmJitRegion, base));
                h16(&e, 0x4770u);                                  /* BX lr */
                if (e.ok) {
                    if (misaligned) bcond_patch(misaligned, C_NE, g_step);
                    bcond_patch(short_, C_LO, g_step);
                    bcond_patch(past, C_HI, g_step);
                }
            }
    g_used = (uint32_t)(((uint8_t *)e.p - g_buf + 3u) & ~3u);
}

static uint32_t load_op(uint8_t op) {
    return op == DOP_LW ? M_LDR : op == DOP_LH ? M_LDRSH : op == DOP_LHU ? M_LDRH : op == DOP_LB ? M_LDRSB : M_LDRB;
}
static uint32_t store_op(uint8_t op) { return op == DOP_SW ? M_STR : op == DOP_SH ? M_STRH : M_STRB; }
/* A float load or store, its region's base in `base`, the offset in r12 */
static void fmem(Em *e, const Decoded *d, int base) {
    switch (d->op) {
    case DOP_FLD: dp_reg(e, DP_ADD, R3, base, R12, SH_LSL, 0); ldrd(e, R2, R12, R3, 0); strd(e, R2, R12, XB, FOFF(d->rd)); break;
    case DOP_FSD: dp_reg(e, DP_ADD, R3, base, R12, SH_LSL, 0); ldrd(e, R2, R12, XB, FOFF(d->rs2)); strd(e, R2, R12, R3, 0); break;
    case DOP_FLW: mem_reg(e, M_LDR, R2, base, R12); box_reg(e, d->rd, R2); break;
    default:      ldr_imm(e, R2, XB, FOFF(d->rs2)); mem_reg(e, M_STR, R2, base, R12); break;   /* FSW: the low word */
    }
}

uint32_t vm_jit_writes(const Decoded *d) { return (uint32_t)int_write(d); }

/* An exit partway through a block: the instructions after it, off the
 * count when the block started, go back on it, and so do their flops. */
typedef struct {
    uint16_t *br;                              /* the branch to it */
    uint32_t  to, written;                     /* the PC; the registers to store */
    uint8_t   cond, not_run, flops;            /* on what; what to give back */
} Side;
/* in_r9: a loop's flops so far are in r9, and join the others (FLOPS_R) */
static void give_back(Em *e, uint32_t not_run, uint32_t flops, int in_r9) {
    if (not_run) h16(e, 0x3100u | not_run);    /* ADDS r1, # */
    if (flops || in_r9) {
        ldr_imm(e, R2, SP, 4);
        if (in_r9) h16(e, 0x4400u | (FLOPS_R << 3) | R2);      /* ADD r2, r9 */
        if (flops) addsubw(e, 0xF2A0u, R2, R2, flops);
        str_imm(e, R2, SP, 4);
    }
}

#define NOTHING_DONE 0xFFu                     /* a stop's operation: frm's, before the first */

static int is_branch(const Decoded *d) { return d->op >= DOP_BEQ && d->op <= DOP_BGEU; }

VmJitBlockFn vm_jit_translate(const Decoded *ops, const uint32_t *pcs, uint32_t n, int *full) {
    *full = 0;
    if (!g_buf || n == 0 || n > VM_JIT_MAX) return NULL;
    /* All of it, or (an ECALL, a CSR, a division...) all but its last:
     * a block that would stop partway, a float block's, runs faster in
     * the interpreter, whole. */
    for (uint32_t k = 0; k + 1u < n; k++)
        if (!vm_jit_translatable(&ops[k])) return NULL;
    if (n == 1 && !vm_jit_translatable(&ops[0])) return NULL;
    const uint32_t pc0 = pcs[0];
    const Decoded *const last = &ops[n - 1];
    const int loop = (is_branch(last) || last->op == DOP_JAL) && pcs[n - 1] + (uint32_t)last->imm == pc0;

    /* What the translated operations use: flops, frm, and the integer
     * registers (how often, and which they write). */
    uint32_t flops = 0, writes = 0;
    int      frm_used = 0;
    uint8_t  uses[32] = { 0 };
    for (uint32_t k = 0; k < n && vm_jit_translatable(&ops[k]); k++) {
        const Decoded *d = &ops[k];
        flops += flops_of(d->op);
        frm_used |= dyn(d);
        const uint32_t reads = int_reads(d);
        for (int g = 1; g < 32; g++) if ((reads >> g) & 1u) uses[g]++;
        const int w = int_write(d);
        if (w) { uses[w]++; writes |= 1u << w; }
    }
    Map map;
    memset(map.host, -1, sizeof map.host);
    map.written = map.loaded = 0;
    uint32_t mapped = 0;
    int      guest[6] = { 0 };                 /* and the other way round */
    for (int i = 0; i < 6; i++) {              /* the most used, twice or more */
        int best = 0;
        for (int g = 1; g < 32; g++)
            if (map.host[g] < 0 && uses[g] >= 2 && (!best || uses[g] > uses[best])) best = g;
        if (!best) break;
        map.host[best] = (int8_t)k_hosts[i];
        guest[i] = best;
        mapped |= 1u << best;
    }

    /* A loop counts its flops in r9, if that's free, not in memory each turn */
    const int flops_r9 = loop && flops && !guest[FLOPS_R - 4];

    uint16_t *const start = (uint16_t *)(g_buf + g_used);
    Em e = { start, (uint16_t *)(g_buf + g_slice[g_cur + 1]), 1 };   /* to the slice's end */
    /* Static: 5 KB, too much for a small task's stack, and the code buffer is
     * one, so there's one translation at a time. */
    static Stop stops[5 * VM_JIT_MAX + 1];     /* five an operation at most (a single's FMA), and frm's */
    static Slow slows[VM_JIT_MAX];
    static Side sides[VM_JIT_MAX];
    static struct { uint16_t flops; uint8_t written; } at[VM_JIT_MAX];   /* before each: flops not done, which of r4-r9 were written */
    int      ns = 0, nsl = 0, nsi = 0, ended = 0;
    uint32_t flops_done = 0;
    uint16_t *loop_late = NULL;                /* a loop's branch when there's no time for another turn */

    h16(&e, 0x3900u | n);                      /* SUBS r1, #n: its instructions off the count, */
    uint16_t *const no_time = bcond_later(&e); /* or back, if there's not that much left */
    if (frm_used) {                            /* frm not round to nearest even: the interpreter */
        ldr_imm(&e, R2, XB, XFCSR);
        tst_imm8(&e, R2, 0xE0);
        stops[ns].br = bcond_later(&e); stops[ns].cond = C_NE; stops[ns++].k = NOTHING_DONE;
    }
    if (loop) {
        fill(&e, &map, mapped);
        map.written = writes & mapped;
        if (flops_r9) movi8(&e, FLOPS_R, 0);
    }
    const uint16_t *const again = e.p;         /* a loop's next turn, once its count is taken */
    if (flops_r9) addsubw(&e, 0xF200u, FLOPS_R, FLOPS_R, flops);
    else if (flops) {                          /* the block's flops: a stop takes back those not done */
        ldr_imm(&e, R2, SP, 4);
        addsubw(&e, 0xF200u, R2, R2, flops);
        str_imm(&e, R2, SP, 4);
    }
    /* The integer registers whose values are known here (a LUI, an ADDI
     * on one): a load or store through one outside the data region skips
     * the fast path, which would only miss. */
    uint32_t known = 1u, kval[32] = { 0 };     /* x0 is 0 */

    for (uint32_t k = 0; k < n && !ended; k++) {
        const Decoded *d = &ops[k];
        const uint32_t pc = pcs[k];
        const int ns0 = ns, nsl0 = nsl;
        at[k].flops = (uint16_t)(flops - flops_done);
        at[k].written = 0;
        for (int i = 0; i < 6; i++)
            if (guest[i] && ((map.written >> guest[i]) & 1u)) at[k].written |= (uint8_t)(1u << i);
        if (!vm_jit_translatable(d)) {         /* the interpreter, from here */
            give_back(&e, n - k, flops - flops_done, 0);
            exit_stop(&e, &map, map.written, pc);
            ended = 1;
            break;
        }
        fill(&e, &map, int_reads(d));
        const uint32_t imm = (uint32_t)d->imm;
        int a, b, r;
        switch (d->op) {
        case DOP_ADDI:
            if (imm == 0) { move(&e, &map, d->rd, d->rs1); break; }
            r = rdst(&map, d->rd, R2);
            if (d->rs1 == 0) mov32(&e, r, imm);
            else { a = rsrc(&e, &map, d->rs1, R2); add_imm(&e, r, a, d->imm); }
            rwb(&e, &map, d->rd, r);
            break;
        case DOP_SLTI: case DOP_SLTIU:
            a = rsrc(&e, &map, d->rs1, R2);
            if (imm < 256u) cmp_imm8(&e, a, imm);
            else { mov32(&e, R3, imm); cmp_reg(&e, a, R3); }
            r = rdst(&map, d->rd, R2);
            movi8(&e, r, 0);
            it1(&e, d->op == DOP_SLTI ? C_LT : C_LO);
            movi8(&e, r, 1);
            rwb(&e, &map, d->rd, r);
            break;
        case DOP_XORI: case DOP_ORI: case DOP_ANDI:
            a = rsrc(&e, &map, d->rs1, R2);
            r = rdst(&map, d->rd, R2);
            if (imm < 256u) {
                if (d->op == DOP_XORI)     eor_imm8(&e, r, a, imm);
                else if (d->op == DOP_ORI) orr_imm8(&e, r, a, imm);
                else                       and_imm8(&e, r, a, imm);
                rwb(&e, &map, d->rd, r);
                break;
            }
            if (d->op == DOP_ANDI && ~imm < 256u) {            /* a mask of the low bits */
                bic_imm8(&e, r, a, ~imm);
                rwb(&e, &map, d->rd, r);
                break;
            }
            if (d->op == DOP_XORI && imm == ~0u) {             /* not */
                mvn(&e, r, a);
                rwb(&e, &map, d->rd, r);
                break;
            }
            mov32(&e, R3, imm);
            dp_reg(&e, d->op == DOP_XORI ? DP_EOR : d->op == DOP_ORI ? DP_ORR : DP_AND, r, a, R3, SH_LSL, 0);
            rwb(&e, &map, d->rd, r);
            break;
        case DOP_SLLI: case DOP_SRLI: case DOP_SRAI:
            a = rsrc(&e, &map, d->rs1, R2);
            r = rdst(&map, d->rd, R2);
            if (imm & 31u)
                shift_imm(&e, r, a, d->op == DOP_SLLI ? SH_LSL : d->op == DOP_SRLI ? SH_LSR : SH_ASR, imm & 31u);
            else if (r != a)
                mov_reg(&e, r, a);
            rwb(&e, &map, d->rd, r);
            break;
        case DOP_ADD: case DOP_SUB: case DOP_XOR: case DOP_OR: case DOP_AND:
        case DOP_SLL: case DOP_SRL: case DOP_SRA: case DOP_SLT: case DOP_SLTU:
        case DOP_MUL: case DOP_MULH: case DOP_MULHU:
            /* What compilers do with x0: mv, neg and snez */
            if (d->op == DOP_ADD && (d->rs1 == 0 || d->rs2 == 0)) {
                move(&e, &map, d->rd, d->rs1 ? d->rs1 : d->rs2);
                break;
            }
            if ((d->op == DOP_SUB || d->op == DOP_SLTU) && d->rs1 == 0) {
                b = rsrc(&e, &map, d->rs2, R3);
                r = rdst(&map, d->rd, R2);
                if (d->op == DOP_SUB) rsb_imm8(&e, r, b, 0);
                else {
                    cmp_imm8(&e, b, 0);
                    movi8(&e, r, 0);
                    it1(&e, C_NE);
                    movi8(&e, r, 1);
                }
                rwb(&e, &map, d->rd, r);
                break;
            }
            a = rsrc(&e, &map, d->rs1, R2);
            b = rsrc(&e, &map, d->rs2, R3);
            r = rdst(&map, d->rd, R2);
            switch (d->op) {
            case DOP_ADD: dp_reg(&e, DP_ADD, r, a, b, SH_LSL, 0); break;
            case DOP_SUB: dp_reg(&e, DP_SUB, r, a, b, SH_LSL, 0); break;
            case DOP_XOR: dp_reg(&e, DP_EOR, r, a, b, SH_LSL, 0); break;
            case DOP_OR:  dp_reg(&e, DP_ORR, r, a, b, SH_LSL, 0); break;
            case DOP_AND: dp_reg(&e, DP_AND, r, a, b, SH_LSL, 0); break;
            case DOP_SLL: case DOP_SRL: case DOP_SRA:          /* RISC-V shifts by the low 5 bits */
                and_imm8(&e, R3, b, 31);
                shift_reg(&e, d->op == DOP_SLL ? SH_LSL : d->op == DOP_SRL ? SH_LSR : SH_ASR, r, a, R3);
                break;
            case DOP_SLT: case DOP_SLTU:
                cmp_reg(&e, a, b);
                movi8(&e, r, 0);
                it1(&e, d->op == DOP_SLT ? C_LT : C_LO);
                movi8(&e, r, 1);
                break;
            case DOP_MUL:   mul(&e, r, a, b); break;
            case DOP_MULH:  mull(&e, 0xFB80u, R12, r, a, b); break;    /* SMULL r12, rd, rs1, rs2 */
            default:        mull(&e, 0xFBA0u, R12, r, a, b); break;    /* UMULL */
            }
            rwb(&e, &map, d->rd, r);
            break;
        case DOP_LUI: case DOP_AUIPC:
            r = rdst(&map, d->rd, R2);
            mov32(&e, r, d->op == DOP_LUI ? imm : pc + imm);
            rwb(&e, &map, d->rd, r);
            break;
        case DOP_LB: case DOP_LBU: case DOP_LH: case DOP_LHU: case DOP_LW: {
            const uint32_t sz = d->op == DOP_LW ? 4u : (d->op == DOP_LH || d->op == DOP_LHU) ? 2u : 1u;
            const int apart = ((known >> d->rs1) & 1u) && ((kval[d->rs1] + imm) >> 30) != 2u;   /* not the data region */
            r = rdst(&map, d->rd, R2);
            if (apart && mem_const(&e, kval[d->rs1] + imm, sz, sz, 0, &stops[ns])) {
                ns++;
                mem_reg(&e, load_op(d->op), r, R3, R12);
                rwb(&e, &map, d->rd, r);
                break;
            }
            Slow *sl = &slows[nsl++];
            if (apart)
                mem_known(&e, kval[d->rs1] + imm, sz, sl);
            else {
                mem_fast(&e, &map, d, sz, sz, sl);
                mem_reg(&e, load_op(d->op), r, RBASE, R12);
            }
            sl->back = e.p;                                    /* the general path comes back here */
            sl->reg = (uint8_t)r;
            rwb(&e, &map, d->rd, r);
            break;
        }
        case DOP_SB: case DOP_SH: case DOP_SW: {
            const uint32_t sz = d->op == DOP_SW ? 4u : d->op == DOP_SH ? 2u : 1u;
            const int apart = ((known >> d->rs1) & 1u) && ((kval[d->rs1] + imm) >> 30) != 2u;
            if (apart && mem_const(&e, kval[d->rs1] + imm, sz, sz, 1, &stops[ns])) {
                ns++;
                mem_reg(&e, store_op(d->op), rsrc(&e, &map, d->rs2, R2), R3, R12);
                break;
            }
            Slow *sl = &slows[nsl++];
            if (apart)
                mem_known(&e, kval[d->rs1] + imm, sz, sl);
            else {
                mem_fast(&e, &map, d, sz, sz, sl);
                b = rsrc(&e, &map, d->rs2, R3);
                mem_reg(&e, store_op(d->op), b, RBASE, R12);
            }
            sl->back = e.p;
            break;
        }
        case DOP_BEQ: case DOP_BNE: case DOP_BLT: case DOP_BGE: case DOP_BLTU: case DOP_BGEU: {
            static const uint8_t k_cond[2][6] = {
                { C_EQ, C_NE, C_LT, C_GE, C_LO, C_HS },
                { C_EQ, C_NE, C_GT, C_LE, C_HI, C_LS },        /* x0 on the left: the right one with 0 */
            };
            const int swap = d->rs1 == 0 && d->rs2 != 0;
            const int cond = k_cond[swap][d->op - DOP_BEQ];
            a = rsrc(&e, &map, swap ? d->rs2 : d->rs1, R2);
            if (swap || d->rs2 == 0) cmp_imm8(&e, a, 0);
            else { b = rsrc(&e, &map, d->rs2, R3); cmp_reg(&e, a, b); }
            uint16_t *br = bcond_later(&e);
            if (k + 1u < n) {                                  /* the block goes on, one way or the other: */
                Side *sd = &sides[nsi++];                      /* out of line, the one it doesn't */
                const int taken = pcs[k + 1] != pc + d->len;
                sd->br = br;
                sd->cond = (uint8_t)(taken ? cond ^ 1 : cond);
                sd->to = taken ? pc + d->len : pc + imm;
                sd->written = map.written;
                sd->not_run = (uint8_t)(n - k - 1u);
                sd->flops = (uint8_t)(flops - flops_done);
                break;
            }
            ended = 1;
            if (loop) {                                        /* its next turn, if there's time for that */
                bcond_patch(br, cond ^ 1, e.p + 5);
                h16(&e, 0x3900u | n);                          /* SUBS r1, #n */
                bcond_patch(bcond_later(&e), C_GE, again);
                loop_late = bcond_later(&e);
                if (flops_r9) give_back(&e, 0, 0, 1);
                exit_link(&e, &map, map.written, pc + d->len);
                break;
            }
            exit_link(&e, &map, map.written, pc + d->len);     /* not taken */
            bcond_patch(br, cond, e.p);
            exit_link(&e, &map, map.written, pc + imm);        /* taken */
            break;
        }
        case DOP_JAL:
            if (d->rd != 32) {
                r = rdst(&map, d->rd, R2);
                mov32(&e, r, pc + d->len);
                rwb(&e, &map, d->rd, r);
            }
            if (k + 1u < n) break;                             /* on, at its target */
            ended = 1;
            if (loop) {
                h16(&e, 0x3900u | n);
                bcond_patch(bcond_later(&e), C_GE, again);
                loop_late = bcond_later(&e);
                break;
            }
            exit_link(&e, &map, map.written, pc + imm);
            break;
        case DOP_JALR:
            if (k + 1u < n) {                                  /* a return, to a call in this block */
                if (d->rd != 32) {
                    r = rdst(&map, d->rd, R2);
                    mov32(&e, r, pc + d->len);
                    rwb(&e, &map, d->rd, r);
                }
                break;
            }
            a = rsrc(&e, &map, d->rs1, R2);                    /* rs1 before rd is written */
            add_imm(&e, R2, a, d->imm);
            bic_imm8(&e, R2, R2, 1);
            if (d->rd != 32) {
                r = rdst(&map, d->rd, R3);
                mov32(&e, r, pc + d->len);
                rwb(&e, &map, d->rd, r);
            }
            flush(&e, &map, map.written);
            /* The target's translation from the table, if it's there:
             * straight to it (its own count check first, as a chained
             * block's); if not, to the interpreter, which puts it there. */
            ubfx(&e, R3, R2, 1, 8);                            /* (pc >> 1) & 255 */
            mov32(&e, R12, (uint32_t)(uintptr_t)g_targets);   /* the table: one, at a fixed address */
            dp_reg(&e, DP_ADD, R3, R12, R3, SH_LSL, 3);
            ldr_imm(&e, R12, R3, offsetof(VmJitTarget, pc));
            cmp_reg(&e, R12, R2);
            {
                uint16_t *miss = bcond_later(&e);
                ldr_imm(&e, R3, R3, offsetof(VmJitTarget, code));
                h16(&e, 0x4718u);                              /* BX r3 */
                bcond_patch(miss, C_NE, e.p);
            }
            h16(&e, 0x2300u | VM_JIT_JUMP);                    /* MOVS r3, #VM_JIT_JUMP; the PC in r2 */
            b_ret(&e);
            ended = 1;
            break;
        case DOP_FLD: case DOP_FSD: case DOP_FLW: case DOP_FSW: {  /* 8 or 4 bytes, 4-aligned */
            const uint32_t sz = (d->op == DOP_FLD || d->op == DOP_FSD) ? 8u : 4u;
            const int apart = ((known >> d->rs1) & 1u) && ((kval[d->rs1] + imm) >> 30) != 2u;   /* a constant's, say */
            if (apart && mem_const(&e, kval[d->rs1] + imm, sz, 4, d->op == DOP_FSD || d->op == DOP_FSW, &stops[ns])) {
                ns++;
                fmem(&e, d, R3);
                break;
            }
            Slow *sl = &slows[nsl++];
            if (apart)
                mem_known(&e, kval[d->rs1] + imm, 4, sl);
            else {
                mem_fast(&e, &map, d, sz, 4, sl);
                fmem(&e, d, RBASE);
            }
            sl->back = e.p;
            break;
        }
        case DOP_FADD_D: case DOP_FSUB_D: case DOP_FMUL_D: case DOP_FDIV_D: {
            static const uint16_t k_hw1[] = { 0xEE30, 0xEE30, 0xEE20, 0xEE80 };
            const int o = d->op - DOP_FADD_D;
            vldr(&e, 0, XB, FOFF(d->rs1));
            vldr(&e, 1, XB, FOFF(d->rs2));
            vop(&e, k_hw1[o], o == 1 ? 0x40u : 0u, 2, 0, 1);
            if (o >= 2) {                                      /* subnormal range: UF is the interpreter's */
                vmov_rrd(&e, R2, R3, 2);
                ubfx(&e, R12, R3, 20, 11);
                cmp_imm8(&e, R12, 1);
                stops[ns].br = bcond_later(&e); stops[ns++].cond = C_LS;
            }
            vstr(&e, 2, XB, FOFF(d->rd));
            break;
        }
        case DOP_FMADD_D: case DOP_FMSUB_D: case DOP_FNMSUB_D: case DOP_FNMADD_D: {
            /* rs3 + rs1*rs2, rs1*rs2 - rs3, rs3 - rs1*rs2, -rs3 - rs1*rs2:
             * VFMA, VFNMS, VFMS, VFNMA, each rounded once */
            static const uint16_t k_hw1[] = { 0xEEA0, 0xEE90, 0xEEA0, 0xEE90 };
            static const uint8_t  k_b6[]  = { 0x00, 0x00, 0x40, 0x40 };
            const int o = d->op - DOP_FMADD_D;
            vldr(&e, 0, XB, FOFF(d->rs1));
            vldr(&e, 1, XB, FOFF(d->rs2));
            vldr(&e, 2, XB, FOFF(imm >> 8));
            vop(&e, k_hw1[o], k_b6[o], 2, 0, 1);
            vmov_rrd(&e, R2, R3, 2);                           /* subnormal range: UF */
            ubfx(&e, R12, R3, 20, 11);
            cmp_imm8(&e, R12, 1);
            stops[ns].br = bcond_later(&e); stops[ns++].cond = C_LS;
            vcmp(&e, 2, 2, 0);                                 /* a NaN: the interpreter redoes it */
            stops[ns].br = bcond_later(&e); stops[ns++].cond = C_VS;
            vstr(&e, 2, XB, FOFF(d->rd));
            break;
        }
        case DOP_FSGNJ_D:                                      /* fmv.d, fneg.d, fabs.d: rs1 with a sign */
            ldrd(&e, R2, R3, XB, FOFF(d->rs1));
            ldr_imm(&e, R12, XB, FOFF(d->rs2) + 4u);           /* rs2's high word */
            if (imm == 1) mvn(&e, R12, R12);
            shift_imm(&e, R12, R12, SH_LSR, 31);
            if (imm == 2) dp_reg(&e, DP_EOR, R3, R3, R12, SH_LSL, 31);
            else          bfi_sign(&e, R3, R12);
            strd(&e, R2, R3, XB, FOFF(d->rd));
            break;
        case DOP_FCMP_D: case DOP_FCMP_S: {                    /* fle, flt, feq */
            static const uint8_t k_cond[] = { C_LS, C_MI, C_EQ };
            const uint32_t p = d->op == DOP_FCMP_S ? P_S : P_D;
            if (p == P_S) {
                ns = unboxed_stop(&e, d->rs1, stops, ns);
                ns = unboxed_stop(&e, d->rs2, stops, ns);
            }
            vldr_p(&e, p, 0, XB, FOFF(d->rs1));
            vldr_p(&e, p, 1, XB, FOFF(d->rs2));
            vcmp_p(&e, p, 0, 1, imm != 2);                     /* fle and flt signal on any NaN */
            stops[ns].br = bcond_later(&e); stops[ns++].cond = C_VS;   /* a NaN: the interpreter's */
            if (d->rd != 0) {
                r = rdst(&map, d->rd, R2);
                movi8(&e, r, 0);
                it1(&e, k_cond[imm & 3u]);
                movi8(&e, r, 1);
                rwb(&e, &map, d->rd, r);
            }
            break;
        }
        case DOP_FCVT_D_W:                                     /* exact */
            a = rsrc(&e, &map, d->rs1, R2);
            vmov_s0(&e, a);
            vcvt_from_s0(&e, 1, !(imm >> 8));
            vstr(&e, 1, XB, FOFF(d->rd));
            break;
        /* Single precision: the same, in s0, s2 and s4, each operand's
         * box checked and each result boxed. */
        case DOP_FADD_S: case DOP_FSUB_S: case DOP_FMUL_S: case DOP_FDIV_S: {
            static const uint16_t k_hw1[] = { 0xEE30, 0xEE30, 0xEE20, 0xEE80 };
            const int o = d->op - DOP_FADD_S;
            ns = unboxed_stop(&e, d->rs1, stops, ns);
            ns = unboxed_stop(&e, d->rs2, stops, ns);
            vldr_p(&e, P_S, 0, XB, FOFF(d->rs1));
            vldr_p(&e, P_S, 1, XB, FOFF(d->rs2));
            vop_p(&e, P_S, k_hw1[o], o == 1 ? 0x40u : 0u, 2, 0, 1);
            if (o >= 2) {                                      /* subnormal range: UF is the interpreter's */
                vmov_rs(&e, R2, 2);
                ubfx(&e, R12, R2, 23, 8);
                cmp_imm8(&e, R12, 1);
                stops[ns].br = bcond_later(&e); stops[ns++].cond = C_LS;
            }
            box_s4(&e, d->rd);
            break;
        }
        case DOP_FMADD_S: case DOP_FMSUB_S: case DOP_FNMSUB_S: case DOP_FNMADD_S: {
            static const uint16_t k_hw1[] = { 0xEEA0, 0xEE90, 0xEEA0, 0xEE90 };
            static const uint8_t  k_b6[]  = { 0x00, 0x00, 0x40, 0x40 };
            const int o = d->op - DOP_FMADD_S;
            ns = unboxed_stop(&e, d->rs1, stops, ns);
            ns = unboxed_stop(&e, d->rs2, stops, ns);
            ns = unboxed_stop(&e, (int)(imm >> 8), stops, ns);
            vldr_p(&e, P_S, 0, XB, FOFF(d->rs1));
            vldr_p(&e, P_S, 1, XB, FOFF(d->rs2));
            vldr_p(&e, P_S, 2, XB, FOFF(imm >> 8));
            vop_p(&e, P_S, k_hw1[o], k_b6[o], 2, 0, 1);
            vmov_rs(&e, R2, 2);                                /* subnormal range: UF */
            ubfx(&e, R12, R2, 23, 8);
            cmp_imm8(&e, R12, 1);
            stops[ns].br = bcond_later(&e); stops[ns++].cond = C_LS;
            vcmp_p(&e, P_S, 2, 2, 0);                          /* a NaN: the interpreter redoes it */
            stops[ns].br = bcond_later(&e); stops[ns++].cond = C_VS;
            box_s4(&e, d->rd);
            break;
        }
        case DOP_FSGNJ_S:                                      /* fmv.s, fneg.s, fabs.s */
            ns = unboxed_stop(&e, d->rs1, stops, ns);
            ns = unboxed_stop(&e, d->rs2, stops, ns);
            ldr_imm(&e, R3, XB, FOFF(d->rs1));
            ldr_imm(&e, R12, XB, FOFF(d->rs2));
            if (imm == 1) mvn(&e, R12, R12);
            shift_imm(&e, R12, R12, SH_LSR, 31);
            if (imm == 2) dp_reg(&e, DP_EOR, R3, R3, R12, SH_LSL, 31);
            else          bfi_sign(&e, R3, R12);
            box_reg(&e, d->rd, R3);
            break;
        case DOP_FCVT_S_W:                                     /* rounds to nearest even above 2^24 */
            a = rsrc(&e, &map, d->rs1, R2);
            vmov_s0(&e, a);
            vcvt_from_s0_p(&e, P_S, 2, !(imm >> 8));
            box_s4(&e, d->rd);
            break;
        case DOP_FMV_X_W:                                      /* the raw low word */
            if (d->rd != 0) {
                r = rdst(&map, d->rd, R2);
                ldr_imm(&e, r, XB, FOFF(d->rs1));
                rwb(&e, &map, d->rd, r);
            }
            break;
        case DOP_FMV_W_X:
            a = rsrc(&e, &map, d->rs1, R3);
            box_reg(&e, d->rd, a);
            break;
        default:                                               /* not reached: vm_jit_translatable() */
            exit_stop(&e, &map, map.written, pc);
            ended = 1;
            break;
        }
        {                                                      /* what's known after it */
            const int w = int_write(d);
            if (w) {
                if (d->op == DOP_LUI)                                   { known |= 1u << w; kval[w] = imm; }
                else if (d->op == DOP_AUIPC)                            { known |= 1u << w; kval[w] = pc + imm; }
                else if (d->op == DOP_ADDI && ((known >> d->rs1) & 1u)) { kval[w] = kval[d->rs1] + imm; known |= 1u << w; }
                else                                                    known &= ~(1u << w);
            }
        }
        for (int i = ns0; i < ns; i++) stops[i].k = (uint8_t)k;
        if (nsl > nsl0) { slows[nsl0].d = d; slows[nsl0].k = (uint8_t)k; }   /* its general path, for later */
        flops_done += flops_of(d->op);
    }
    if (!ended) exit_link(&e, &map, map.written, pcs[n - 1] + last->len);   /* a block cut short: on to the next */

    for (int i = 0; i < nsi && e.ok; i++) {    /* the exits partway */
        const Side *sd = &sides[i];
        bcond_patch(sd->br, sd->cond, e.p);
        give_back(&e, sd->not_run, sd->flops, flops_r9);
        exit_link(&e, &map, sd->written, sd->to);
    }

    if (loop_late && e.ok) {                   /* no time for a loop's next turn: as if it had yet to start */
        bw_encode(loop_late, (uintptr_t)e.p);
        if (flops_r9) give_back(&e, 0, 0, 1);
        flush(&e, &map, map.written);
        uint16_t *over = e.p;
        h32(&e, 0, 0);
        if (e.ok) bw_encode(over, (uintptr_t)(e.p + 4));   /* past the block's words */
    }
    const uint16_t *const about = e.p;         /* the block's words, for its stops (vm_jit_stopped) */
    uint32_t regs = (flops ? STOP_FLOPS : 0) | (flops_r9 ? STOP_FLOPS_R : 0);
    for (int i = 0; i < 6; i++) regs |= (uint32_t)guest[i] << (5 * i);
    word(&e, pc0);
    word(&e, regs);
    if (e.ok) bcond_patch(no_time, C_MI, e.p); /* out of time: back, nothing loaded or done */
    h16(&e, 0x3100u | n);                      /* ADDS r1, #n: the count as it was */
    bl(&e, g_next);

#define STOP_DATA(k_)                                                           \
    do {                                                                        \
        const uint32_t none_ = (k_) == NOTHING_DONE, j_ = none_ ? 0 : (k_);     \
        if (flops) h16(&e, none_ ? 0u : at[j_].flops);                          \
        h16(&e, ((pcs[j_] - pc0) >> 1) & 0xFFFFu);                              \
        const uint32_t back_ = (uint32_t)(e.p - about);                         \
        word(&e, (n - j_ - 1u) | (none_ ? 0u : (uint32_t)at[j_].written << 6) | back_ << 12); \
    } while (0)

    for (int i = 0; i < nsl && e.ok; i++) {    /* the loads' and stores' general paths */
        Slow *sl = &slows[i];
        const Decoded *d = sl->d;
        const int is_f = d->op >= DOP_FLW;
        const int store = d->op == DOP_SB || d->op == DOP_SH || d->op == DOP_SW || d->op == DOP_FSD || d->op == DOP_FSW;
        const uint32_t sz = (d->op == DOP_FLD || d->op == DOP_FSD) ? 8u : (d->op == DOP_LW || d->op == DOP_SW ||
                            d->op == DOP_FLW || d->op == DOP_FSW) ? 4u : (d->op == DOP_LH || d->op == DOP_LHU ||
                            d->op == DOP_SH) ? 2u : 1u;
        STOP_DATA(sl->k);
        if (!e.ok) break;
        if (sl->cond == ALWAYS) bw_encode(sl->br, (uintptr_t)e.p);
        else                    bcond_patch(sl->br, sl->cond, e.p);
        bl(&e, g_check[log2sz(sz)][sl->align > 1][store]);
        if (is_f)       fmem(&e, d, R3);
        else if (store) mem_reg(&e, store_op(d->op), rsrc(&e, &map, d->rs2, R2), R3, R12);
        else            mem_reg(&e, load_op(d->op), sl->reg, R3, R12);
        { uint16_t *at = e.p; h32(&e, 0, 0); if (e.ok) bw_encode(at, (uintptr_t)sl->back); }   /* B.W back */
    }

    const uint16_t *stub = NULL;               /* the other stops: that instruction in the interpreter */
    for (int i = 0; i < ns && e.ok; i++) {
        if (!stub || stops[i].k != stops[i - 1].k) {             /* one stub an instruction */
            STOP_DATA(stops[i].k);
            stub = e.p;
            bl(&e, g_step);
        }
        if (e.ok) bcond_patch(stops[i].br, stops[i].cond, stub);
    }
#undef STOP_DATA
    if (!e.ok) { *full = 1; return NULL; }     /* not in what's left of the slice */

    uint32_t bytes = (uint32_t)((uint8_t *)e.p - (uint8_t *)start);
    g_used += (bytes + 3u) & ~3u;
    code_written(start, e.p);
    return (VmJitBlockFn)((uintptr_t)start | 1u);              /* Thumb */
}

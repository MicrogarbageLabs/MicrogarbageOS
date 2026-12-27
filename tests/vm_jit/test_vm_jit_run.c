/* The translator against the interpreter: a program runs twice, once
 * interpreted and once translated, and must stop at the same places after
 * the same number of instructions, with the same registers, and leave the
 * same memory. The programs are the examples' guests and two kinds of
 * random ones (vm_jit.hxproj says how to run this).
 *
 * To look into a random program that fails, the message gives its seed.
 * Public domain (CC0). No warranty. */

#define _GNU_SOURCE
#include <sys/mman.h>

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "vm_jit_run"
#include "hxtests.h"
#include "vm/vm_core.h"
#include "vm/vm_jit.h"
#define EXAMPLES_DIR "../../examples"
#include "../../src/vm/tests/example_elf.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { JIT_BYTES = JIT_BUFFER_KB * 1024 };

#define SLOW .timeout_ms = 300000       /* seconds here, but a CI machine is slower and busier */

static uint8_t *g_jit;

static void translate(bool on) {
    if (!g_jit) {
        g_jit = mmap(NULL, JIT_BYTES, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        HXREQUIRE(g_jit != MAP_FAILED);
    }
    vm_jit_set_code_buffer(on ? g_jit : NULL, on ? JIT_BYTES : 0);
    vm_code_changed();
}

/* So a comparison that never translated anything can't pass */
static bool translated_something(void) {
    for (int i = 0; i < JIT_BYTES; i++) if (g_jit[i]) return true;
    return false;
}

/* What a run came to: a hash of the state at every stop, and the end's */
typedef struct { uint32_t hash, pc; uint64_t steps; unsigned stops; } Outcome;

static void hash(Outcome *o, const void *p, size_t n) {
    const uint8_t *b = p;
    while (n--) o->hash = (o->hash ^ *b++) * 16777619u;
}

enum { REGS_BYTES = 32 * 4 };           /* regs[32] is where writes to x0 go: not the guest's */

static void hash_cpu(Outcome *o, const VmCpu *cpu) {
    hash(o, cpu->regs, REGS_BYTES);
    hash(o, cpu->fregs, sizeof cpu->fregs);
    hash(o, &cpu->fcsr, sizeof cpu->fcsr);
    hash(o, &cpu->pc, sizeof cpu->pc);
    hash(o, &cpu->instructions_retired, sizeof cpu->instructions_retired);
    hash(o, &cpu->flops_retired, sizeof cpu->flops_retired);
    hash(o, &o->steps, sizeof o->steps);
}

/* A slice, as the scheduler gives them: it ends at a block's start, or, for
 * the last, exactly, so both runs end at the same instruction */
static VmStepResult slice(VmCpu *cpu, Outcome *o, uint64_t max, uint32_t quantum) {
    uint32_t ran = 0;
    VmStepResult r = max - o->steps < quantum ? vm_step(cpu, (uint32_t)(max - o->steps), &ran)
                                              : vm_step_slice(cpu, quantum, &ran);
    o->steps += ran;
    return r;
}

static void region(VmCpu *cpu, int i, void *base, uint32_t length, bool writable) {
    cpu->regions[i].base = base;
    cpu->regions[i].length = length;
    cpu->regions[i].writable = writable;
}

/* ---- The examples' guests ------------------------------------------------ */

static uint8_t g_code[1 << 18], g_rodata[1 << 18], g_data[1 << 20];

/* Runs a guest with no OS under it: a syscall returns 0, but for the clock,
 * which goes by instructions, and write, which takes it all. Enough for the
 * benchmarks and the demos that draw. */
static Outcome run_guest(const char *path, uint64_t max, uint32_t quantum, bool jit) {
    static uint8_t elf[1 << 20];
    FILE *f = fopen(path, "rb");
    HXREQUIRE(f != NULL);
    size_t size = fread(elf, 1, sizeof elf, f);
    fclose(f);
    HXREQUIRE(size > 52 && size < sizeof elf);

    memset(g_code, 0, sizeof g_code);
    memset(g_rodata, 0, sizeof g_rodata);
    memset(g_data, 0, sizeof g_data);
    uint32_t used[3] = { 0 }, entry, phoff;
    uint16_t phnum;
    memcpy(&entry, elf + 24, 4);
    memcpy(&phoff, elf + 28, 4);
    memcpy(&phnum, elf + 44, 2);
    for (uint32_t i = 0; i < phnum; i++) {
        uint32_t ph[8];                         /* type, offset, vaddr, paddr, filesz, memsz, .. */
        memcpy(ph, elf + phoff + 32u * i, sizeof ph);
        if (ph[0] != 1) continue;
        uint32_t r = ph[2] >> 30, at = ph[2] & 0x3FFFFFFFu;
        HXREQUIRE(r < 3);
        HXREQUIRE(at + ph[4] <= (r == 2 ? sizeof g_data : sizeof g_code) && ph[1] + ph[4] <= size);
        memcpy((r == 0 ? g_code : r == 1 ? g_rodata : g_data) + at, elf + ph[1], ph[4]);
        used[r] = at + ph[4];
    }

    static VmCpu cpu;
    vm_init(&cpu, 0);
    region(&cpu, 0, g_code, used[0], false);
    region(&cpu, 1, g_rodata, used[1], false);
    region(&cpu, 2, g_data, sizeof g_data, true);
    cpu.pc = entry;
    cpu.regs[2] = 0x80000000u + sizeof g_data;
    translate(jit);

    Outcome o = { .hash = 2166136261u };
    while (o.steps < max) {
        VmStepResult r = slice(&cpu, &o, max, quantum);
        if (r == VM_STEP_QUANTUM_EXPIRED) continue;
        hash_cpu(&o, &cpu);
        o.stops++;
        if (r != VM_STEP_ECALL) break;
        uint32_t call = cpu.regs[17];
        if (call == 93) break;                  /* exit */
        cpu.regs[10] = call == 64   ? cpu.regs[12]                      /* write */
                     : call == 1043 ? (uint32_t)(o.steps / 43000)       /* ticks, a millisecond each */
                     : call == 1044 ? 1000 : 0;
        cpu.pc = cpu.trap_pc + 4;
    }
    hash_cpu(&o, &cpu);
    hash(&o, g_data, sizeof g_data);
    o.pc = cpu.pc;
    return o;
}

static void compare_guest(const char *target, const char *file) {
    const char *path = example_elf("05_shell/host_files_src", target, file);
    if (!path) hxtests_skip(EXAMPLE_ELF_SKIP_MSG("05_shell/host_files_src"));
    static const uint32_t quanta[] = { 100, 20000 };
    for (size_t i = 0; i < sizeof quanta / sizeof *quanta; i++) {
        Outcome a = run_guest(path, GUEST_STEPS, quanta[i], false);
        Outcome b = run_guest(path, GUEST_STEPS, quanta[i], true);
        printf("%s, slices of %u: %llu instructions, %u stops, ends at %x\n", target, (unsigned)quanta[i],
               (unsigned long long)a.steps, a.stops, (unsigned)a.pc);
        HXREQUIRE_EQ_UINT(a.steps, b.steps);
        HXREQUIRE_EQ_UINT(a.stops, b.stops);
        HXREQUIRE_EQ_UINT(a.pc, b.pc);
        HXREQUIRE_EQ_UINT(a.hash, b.hash);
        HXREQUIRE(translated_something());
    }
}

HXTEST(coremark, SLOW)    { compare_guest("coremark",    "coremark.elf"); }
HXTEST(linpack, SLOW)     { compare_guest("linpack",     "linpack.elf"); }
HXTEST(linpacks, SLOW)    { compare_guest("linpacks",    "linpacks.elf"); }
HXTEST(whetstone, SLOW)   { compare_guest("whetstone",   "whetstone.elf"); }
HXTEST(fputest, SLOW)     { compare_guest("fputest",     "fputest.elf"); }
HXTEST(fire, SLOW)        { compare_guest("fire",        "fire.elf"); }
HXTEST(musicplayer, SLOW) { compare_guest("musicplayer", "musicplayer.elf"); }
HXTEST(audiotest, SLOW)   { compare_guest("audiotest",   "audiotest.elf"); }
HXTEST(fsdemo, SLOW)      { compare_guest("fsdemo",      "fsdemo.elf"); }

/* ---- Random programs ------------------------------------------------------ */

enum { WORDS = 512, MEM = 4096, MEM_WRITABLE = 4000 };

static uint32_t g_rnd;
static uint32_t g_prog[WORDS];
static uint32_t g_len;

static uint32_t rnd(void) {
    g_rnd ^= g_rnd << 13;
    g_rnd ^= g_rnd >> 17;
    g_rnd ^= g_rnd << 5;
    return g_rnd;
}
static uint32_t below(uint32_t n) { return rnd() % n; }

/* The registers random code writes: few, so what one instruction leaves the
 * next ones use. Not the stack pointer, x1 (but by a call), nor x18 to x29,
 * which count the made programs' loops. */
static uint32_t reg(void) {
    static const uint8_t r[] = { 0, 5, 6, 7, 10, 11, 12, 13, 14, 15, 16, 17 };
    return r[below(sizeof r)];
}

static uint32_t enc_i(uint32_t op, uint32_t f3, uint32_t rd, uint32_t rs1, uint32_t imm) {
    return (imm & 0xFFFu) << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op;
}
static uint32_t enc_r(uint32_t op, uint32_t f7, uint32_t f3, uint32_t rd, uint32_t rs1, uint32_t rs2) {
    return f7 << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op;
}
static uint32_t enc_s(uint32_t op, uint32_t f3, uint32_t rs1, uint32_t rs2, uint32_t imm) {
    return enc_r(op, imm >> 5 & 0x7Fu, f3, imm & 31u, rs1, rs2);
}
static uint32_t enc_b(uint32_t f3, uint32_t rs1, uint32_t rs2, int32_t offset) {
    uint32_t u = (uint32_t)offset;
    return (u >> 12 & 1u) << 31 | (u >> 5 & 63u) << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 |
           (u >> 1 & 15u) << 8 | (u >> 11 & 1u) << 7 | 0x63u;
}
static uint32_t enc_j(uint32_t rd, int32_t offset) {
    uint32_t u = (uint32_t)offset;
    return (u >> 20 & 1u) << 31 | (u >> 1 & 1023u) << 21 | (u >> 11 & 1u) << 20 | (u >> 12 & 255u) << 12 |
           rd << 7 | 0x6Fu;
}
#define RET (1u << 15 | 0x67u)

static const uint8_t branches[] = { 0, 1, 4, 5, 6, 7 };

/* A float instruction, single or double: loads, stores, moves, compares,
 * conversions, arithmetic and fused multiply-adds */
static uint32_t random_float(void) {
    uint32_t d = below(2), fd = below(6), fa = below(6), fb = below(6), at = rnd() & 0x7F8u;
    switch (below(9)) {
    case 0:  return enc_i(0x07, d ? 3 : 2, fd, 2, at);
    case 1:  return enc_s(0x27, d ? 3 : 2, 2, fb, at);
    case 2:  return enc_r(0x53, 0x68 | d, 7, fd, reg(), below(2));              /* from an integer */
    case 3:  return enc_r(0x53, 0x50 | d, below(3), reg(), fa, fb);             /* FLE, FLT, FEQ */
    case 4:  return enc_r(0x53, below(6) << 2 | d, below(3), fd, fa, fb);
    case 5:  return enc_r(0x43, below(6) << 2 | d, 7, fd, fa, fb);              /* FMADD.. */
    case 6:  return below(2) ? enc_r(0x53, 0x70, 0, reg(), fa, 0) : enc_r(0x53, 0x78, 0, fd, reg(), 0);
    default: return enc_r(0x53, below(4) << 2 | d, 7, fd, fa, fb);
    }
}

/* One that isn't a jump. A few loads and stores go where a register points,
 * or aren't aligned: most of those fault. */
static uint32_t random_op(void) {
    static const uint8_t loads[] = { 0, 1, 2, 2, 4, 5 };
    uint32_t k = below(100);
    uint32_t base = below(40) ? 2 : reg(), at = below(40) ? rnd() & 0x7FCu : rnd() & 0xFFFu;
    if (k < 4)  return (below(3) ? below(2) + 1u : rnd()) << 30 | reg() << 7 | 0x37u;   /* LUI: rodata, data */
    if (k < 20) return enc_i(0x03, loads[below(sizeof loads)], reg(), base, at);
    if (k < 32) return enc_s(0x23, below(4) ? 2 : below(3), base, reg(), at);
    if (k < 56) {
        uint32_t f3 = below(8), imm = rnd() & 0xFFFu;
        if (f3 == 1) imm &= 31u;
        if (f3 == 5) imm = (imm & 31u) | (below(2) ? 0x400u : 0u);
        return enc_i(0x13, f3, reg(), reg(), imm);
    }
    if (k < 84) {
        uint32_t f3 = below(8), f7 = 0;
        if (!below(4)) { f7 = 1; if (below(4)) f3 &= 3u; }                      /* MUL.., a few DIVs */
        else if ((f3 == 0 || f3 == 5) && below(2)) f7 = 0x20;                   /* SUB, SRA */
        return enc_r(0x33, f7, f3, reg(), reg(), reg());
    }
    return random_float();
}

/* Anything anywhere: branches, calls and returns to wherever. Mostly tight
 * loops, code jumped into the middle of, and faults. */
static void make_soup(void) {
    g_len = 200;
    for (int i = 0; i < (int)g_len; i++) {
        int to = below(4) ? 1 + (int)below(12) : -(int)below(14);
        if (i + to < 0 || i + to >= (int)g_len) to = 1;
        uint32_t k = below(100);
        g_prog[i] = k < 20 ? enc_b(branches[below(6)], reg(), reg(), 4 * to)
                  : k < 26 ? enc_j(below(2), 4 * to)
                  : k < 29 ? RET | (below(4) ? 0u : 4u << 20)            /* or to the instruction after */
                  : k < 30 ? enc_i(0x13, 0, 1, 1, 4)                             /* a return to elsewhere */
                  : random_op();
    }
    g_prog[g_len] = enc_j(0, -4 * (int)below(g_len));
    g_len++;
}

static void emit(uint32_t w) { HXREQUIRE(g_len < WORDS); g_prog[g_len++] = w; }
static void patch(uint32_t at, uint32_t w) { g_prog[at] = w; }
static int32_t from(uint32_t at) { return 4 * (int32_t)(g_len - at); }


/* A table in the read-only data: its address, an index, usually, a load */
static void emit_table(void) {
    uint32_t a = 5 + below(3), i = 10 + below(8);
    emit(1u << 30 | a << 7 | 0x37u);                                            /* LUI */
    emit(enc_i(0x13, 7, i, reg(), 0x7FC));                                      /* ANDI */
    if (below(4)) emit(enc_r(0x33, 0, 0, a, a, i));                             /* ADD */
    emit(enc_i(0x03, 2, reg(), a, rnd() & 0x7FCu));                             /* LW */
}

static void emit_ops(uint32_t n) {
    while (n--) if (below(16)) emit(random_op()); else emit_table();
}

static void emit_call(uint32_t to) {
    emit(enc_j(1, 4 * ((int32_t)to - (int32_t)g_len)));
    emit(random_op());                                                          /* a return may pass it over */
}

/* A return: a few go to the instruction after the one after the call */
static void emit_return(void) {
    uint32_t k = below(8);
    if (k == 0) emit(enc_i(0x13, 0, 1, 1, 4));
    emit(k == 1 ? RET | 4u << 20 : RET);
}

/* A branch over some code, or an if and an else. Half go by a loop's count,
 * so they go one way more than the other: the side a path should follow. */
static void emit_if(uint32_t count) {
    uint32_t f3 = branches[below(6)], a = reg(), b = reg();
    if (below(2)) {
        emit(enc_i(0x13, 7, 5, count, 7));                                      /* ANDI x5, count, 7 */
        f3 = below(2);
        a = 5;
        b = 0;
    }
    uint32_t branch = g_len;
    emit(0);
    emit_ops(1 + below(6));
    if (below(2)) {
        uint32_t jump = g_len;
        emit(0);
        patch(branch, enc_b(f3, a, b, from(branch)));
        emit_ops(1 + below(6));
        patch(jump, enc_j(0, from(jump)));
    } else {
        patch(branch, enc_b(f3, a, b, from(branch)));
    }
}

/* What a compiler makes: functions with counted loops, with ifs and shorter
 * loops in them, that call the ones made before them; and a main loop. Half
 * have no loop and little code, so a path can go through one or two of them
 * and back out by their returns. */
static void make_functions(void) {
    enum { FUNCTIONS = 5 };
    uint32_t start[FUNCTIONS];
    g_len = 0;
    emit(0);                                                                    /* to the main loop */
    for (uint32_t f = 0; f < FUNCTIONS; f++) {
        uint32_t outer = 18 + f, inner = 24 + f;
        bool calls = f > 0 && below(3), loops = below(2);
        start[f] = g_len;
        if (calls) emit(enc_s(0x23, 2, 2, 1, 0xFE0u + 4 * f));                  /* SW ra, below the stack pointer */
        if (loops) {
            emit_ops(below(4));
            emit(enc_i(0x13, 0, outer, 0, 1 + below(calls ? 4 : 24)));
        }
        uint32_t loop = g_len;
        for (uint32_t n = loops ? 1 + below(4) : below(2); n; n--) {
            switch (loops ? below(4) : 1 + below(3)) {
            case 0: {
                emit(enc_i(0x13, 0, inner, 0, 1 + below(20)));
                uint32_t top = g_len;
                emit_ops(1 + below(8));
                if (below(2)) emit_if(inner);
                emit(enc_i(0x13, 0, inner, inner, 0xFFF));                      /* less one */
                emit(enc_b(1, inner, 0, -from(top)));
                break;
            }
            case 1:  emit_ops(1 + below(8)); break;
            default: emit_if(outer); break;
            }
        }
        if (calls) emit_call(start[below(f)]);
        if (calls && below(2)) { emit_ops(below(3)); emit_call(start[below(f)]); }
        if (loops) {
            emit(enc_i(0x13, 0, outer, outer, 0xFFF));
            emit(enc_b(1, outer, 0, -from(loop)));
        }
        if (calls) emit(enc_i(0x03, 2, 1, 2, 0xFE0u + 4 * f));
        emit_return();
    }
    patch(0, enc_j(0, from(0)));
    uint32_t top = g_len;
    for (int i = 0; i < 4; i++) {
        emit_ops(below(4));
        emit_call(start[below(FUNCTIONS)]);
    }
    emit(enc_j(0, -from(top)));
}

/* Runs g_prog. A fault is passed over, and the soup, which could otherwise
 * end up faulting in one place for good, gets a new start as well. */
static Outcome run_random(const uint32_t regs[32], const uint8_t *mem, uint32_t quantum, bool soup, bool jit) {
    static uint8_t data[MEM];
    static VmCpu cpu;
    memcpy(data, mem + MEM, MEM);
    vm_init(&cpu, 0);
    region(&cpu, 0, g_prog, 4 * g_len, false);
    region(&cpu, 1, (void *)(uintptr_t)mem, MEM, false);
    region(&cpu, 2, data, MEM_WRITABLE, true);
    memcpy(cpu.regs, regs, REGS_BYTES);
    cpu.pc = 0;
    translate(jit);

    Outcome o = { .hash = 2166136261u };
    while (o.steps < 60000) {
        VmStepResult r = slice(&cpu, &o, 60000, quantum);
        if (r == VM_STEP_QUANTUM_EXPIRED) continue;
        hash_cpu(&o, &cpu);
        hash(&o, &cpu.trap_cause, sizeof cpu.trap_cause);
        o.stops++;
        o.steps++;
        cpu.pc += 4;
        if (cpu.pc >= 4 * g_len || (cpu.pc & 1u)) cpu.pc = 4 * (o.stops * 7 % g_len);
        if (soup) {
            cpu.regs[1 + o.stops % 31] = 0x80000000u + o.stops * 52 % 3900;
            cpu.regs[2] = 0x80000800u;
        }
    }
    hash_cpu(&o, &cpu);
    hash(&o, data, sizeof data);
    o.pc = cpu.pc;
    return o;
}

static void compare_random(uint32_t first, bool soup) {
    enum { PROGRAMS = 500 };
    static const uint32_t quanta[] = { 37, 300, 5000, 20000 };
    unsigned long stops = 0;
    for (uint32_t seed = first; seed < first + PROGRAMS; seed++) {
        static uint8_t mem[2 * MEM];                    /* the read-only data, then the data at the start */
        uint32_t regs[32];
        g_rnd = seed * 2654435761u | 1u;
        for (int i = 0; i < 8; i++) rnd();
        if (soup) make_soup(); else make_functions();
        for (size_t i = 0; i < sizeof mem; i++) mem[i] = (uint8_t)(rnd() >> 8);
        for (int i = 0; i < 32; i++) regs[i] = below(3) ? 0x80000000u + (below(3900) & ~3u) : rnd();
        regs[0] = 0;
        regs[1] = 4 * below(g_len);
        regs[2] = 0x80000800u;

        uint32_t quantum = quanta[seed % 4];
        Outcome a = run_random(regs, mem, quantum, soup, false);
        Outcome b = run_random(regs, mem, quantum, soup, true);
        stops += a.stops;
        if (a.hash != b.hash)
            printf("seed %u, slices of %u: interpreted, %u faults and ends at %x; translated, %u and at %x\n",
                   (unsigned)seed, (unsigned)quantum, a.stops, (unsigned)a.pc, b.stops, (unsigned)b.pc);
        HXREQUIRE_EQ_UINT(a.hash, b.hash);
    }
    printf("%u programs, %lu faults\n", (unsigned)PROGRAMS, stops);
    HXREQUIRE(translated_something());
}

HXTEST(random_code_1, SLOW)      { compare_random(1, true); }
HXTEST(random_code_2, SLOW)      { compare_random(10001, true); }
HXTEST(random_functions_1, SLOW) { compare_random(1, false); }
HXTEST(random_functions_2, SLOW) { compare_random(10001, false); }

HXTESTS_MAIN()

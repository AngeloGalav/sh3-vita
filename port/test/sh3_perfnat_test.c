// Differential test of src/host/sh3_perfnat.c: every native against the recompiled original (F_xxx_orig) on random
// inputs. Compared: eax (where callers use it), the preserved registers, esp, the x87 top and ST(0), and the guest
// memory both may write. Links the host objects, with main renamed in src/pc/main.o; argv[1] = patched sh3.exe, argv[2] = scale.
#include "rt.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define FNS(X) X(006634a0, nat_floor) X(00667a7f, nat_getptd) X(0066405e, nat_rand) X(00663a30, nat_qsort) \
    X(0048c290, nat_clip_near) X(0048c4e0, nat_push_quad) X(004f3300, nat_seg_quad) X(0048e140, nat_shadow_volume) \
    X(0048f040, nat_shadow_strip) X(0060bfa0, nat_prand) X(00475fb0, nat_particle_fade) X(00478150, nat_fx_list_add)
#define D(a, n) void F_##a##_orig(CPU *); void n(CPU *);
FNS(D)

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static float rf(float m) { return ((int32_t)(rnd() % 2000001) - 1000000) * 1e-6f * m; }

static uint32_t A;                        // scratch block in the guest heap
#define ASZ 0x60000u
static CPU *base;
typedef struct { uint32_t at, n; } Reg;
static Reg regs[] = {{0, ASZ}, {0xb54400u, 0x2000u}, {0x8e2380u, 0x2100u}, {0x7142100u, 0x1f00u}, {0, 0x88u}};
enum { NREG = sizeof regs / sizeof *regs };
static uint8_t *before[NREG], *after[NREG];
static void save(uint8_t **t) { for (int i = 0; i < NREG; i++) memcpy(t[i], g_mem + regs[i].at, regs[i].n); }
static void load(uint8_t **t) { for (int i = 0; i < NREG; i++) memcpy(g_mem + regs[i].at, t[i], regs[i].n); }

static unsigned total_bad, caps, quads;
typedef struct { const char *name; unsigned n, bad, hit; } Stat;
static void F(uint32_t a, float f) { uint8_t *mb = g_mem; W32(a, rt_u32f(f)); }

static void one(Stat *s, gfn orig, gfn nat, int nargs, const uint32_t *args, int eax, int st) {
    uint8_t *mb = g_mem;
    CPU o = *base, n;
    o.esp = base->esp - 0x4000;
    o.ebx = rnd(); o.esi = rnd(); o.edi = rnd(); o.ebp = rnd(); o.ftop = rnd() & 7;
    W32(o.esp, 0x12345678u);
    for (int i = 0; i < nargs; i++) W32(o.esp + 4 + 4 * i, args[i]);
    n = o;
    uint32_t want_esp = o.esp + 4;
    save(before);
    orig(&o);
    save(after);
    load(before);
    for (int i = 0; i < nargs; i++) W32(n.esp + 4 + 4 * i, args[i]);
    nat(&n);
    const char *w = NULL;
    if (n.esp != o.esp || o.esp != want_esp) w = "esp";
    else if (n.ebx != o.ebx || n.esi != o.esi || n.edi != o.edi || n.ebp != o.ebp) w = "ebx/esi/edi/ebp";
    else if (n.ftop != o.ftop) w = "x87 top";
    else if (eax && n.eax != o.eax) w = "eax";
    else if (st && memcmp(&n.st[n.ftop], &o.st[o.ftop], 8)) w = "st0";
    for (int i = 0; i < NREG && !w; i++)
        if (memcmp(g_mem + regs[i].at, after[i], regs[i].n))
        for (uint32_t k = 0; k < regs[i].n && !w; k += 4)
            if (memcmp(g_mem + regs[i].at + k, after[i] + k, 4)) {
                static char t[96];
                snprintf(t, sizeof t, "memory region %d +%x: native %08x original %08x", i, k, R32(regs[i].at + k), *(uint32_t *)(after[i] + k));
                w = t;
            }
    s->n++; caps += R32(0xb544a8u); quads += R32(0xb544a0u);
    if (eax ? o.eax != 0 : 1) s->hit++;
    if (w && s->bad++ < 5) printf("  MISMATCH %s #%u: %s\n", s->name, s->n, w);
}
static void report(Stat *s) { printf("%-20s %7u calls, %7u non-trivial, %u different\n", s->name, s->n, s->hit, s->bad); total_bad += s->bad; }
static void get_transform(CPU *c) {   // IDirect3DDevice8::GetTransform(this, state, matrix), fixed view matrix
    uint8_t *mb = g_mem;
    memcpy(mb + R32(c->esp + 12), mb + A + 0x400, 64);
    c->eax = 0; c->esp += 16;
}
static void rigid(uint32_t at, float t) {
    float a = rf(3.1f), b = rf(3.1f), ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
    float m[16] = {ca, sa * sb, sa * cb, 0, 0, cb, -sb, 0, -sa, ca * sb, ca * cb, 0, rf(t), rf(t), rf(t), 1};
    memcpy(g_mem + at, m, 64);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    unsigned k = argc > 2 ? atoi(argv[2]) : 1;
    if (rt_init(256u << 20) || rt_load_exe(argv[1])) { puts("init failed"); return 2; }
    rt_fill_iat();
    base = rt_new_cpu(1 << 20);
    uint8_t *mb = g_mem;
    CPU *extra = rt_new_cpu(ASZ + 0x40000); (void)extra;
    A = extra->esp - ASZ - 0x1000; A &= ~0xffu;
    uint32_t ptd = A + 0x200;
    W32(0x7296b8u, 3); W32(base->fs_base + 0xe10 + 12, ptd); W32(ptd + 0x14, 1);
    regs[0].at = A; regs[0].n = 0x5000;   // the shadows use all of it
    regs[4].at = ptd;
    for (int i = 0; i < NREG; i++) { before[i] = malloc(ASZ); after[i] = malloc(ASZ); }
    F(0x72c26cu, 10.f);
    uint32_t a[8];
#define RUN(nm, addr, nat, cnt, nargs, eax, st, ...) { Stat s = {nm}; \
        for (unsigned it = 0; it < (cnt) * k; it++) { __VA_ARGS__; one(&s, F_##addr##_orig, nat, nargs, a, eax, st); } report(&s); if (strstr(nm, "shadow")) printf("  %u quads, %u caps\n", quads, caps); }

    RUN("floor", 006634a0, nat_floor, 20000, 2, 0, 1, {
        double d = it % 3 ? rf(1000.f) : (double)(int)rf(50.f); if (it % 97 == 0) d = -0.0; if (it % 101 == 0) d = 1e18 * rf(1);
        memcpy(a, &d, 8); })
    RUN("getptd", 00667a7f, nat_getptd, 200, 0, 1, 0, {})
    RUN("rand", 0066405e, nat_rand, 20000, 0, 1, 0, { W32(ptd + 0x14, rnd()); })
    RUN("prand", 0060bfa0, nat_prand, 20000, 2, 0, 1, { W32(ptd + 0x14, rnd()); a[0] = rt_u32f(rf(5)); a[1] = rt_u32f(fabsf(rf(2)) + .01f); })
    static const uint32_t cmps[6] = {0x5f49b0u, 0x591220u, 0x5e2290u, 0x4399a0u, 0x462240u, 0x600700u};
    for (int q = 0; q < 6; q++) {
        char nm[32]; snprintf(nm, sizeof nm, "qsort cmp %x", cmps[q]);
        RUN(nm, 00663a30, nat_qsort, 1500, 4, 0, 0, {
            uint32_t n = rnd() % 120; uint32_t w = 12 + 4 * (rnd() % 4);
            for (uint32_t i = 0; i < 0x1000; i += 4) W32(A + 0x1000 + i, q == 3 || q == 4 ? rt_u32f((int)rf(20)) : q == 5 ? A + 0x3000 + 16 * (rnd() % 200) : rnd() % 40);
            for (uint32_t i = 0; i < 0x1000; i += 4) W32(A + 0x3000 + i, rnd() % 50);
            a[0] = A + 0x1000; a[1] = n; a[2] = w; a[3] = cmps[q]; })
    }
    RUN("clip_near", 0048c290, nat_clip_near, 20000, 3, 1, 0, {
        for (int i = 0; i < 8; i++) F(A + 0x1000 + 4 * i, rf(i % 4 == 2 ? 40.f : 60.f));
        if (it % 50 == 0) memcpy(mb + A + 0x1010, mb + A + 0x1000, 12);
        a[0] = A + 0x1100; a[1] = A + 0x1000; a[2] = A + 0x1010; })
    RUN("push_quad", 0048c4e0, nat_push_quad, 5000, 4, 0, 0, {
        for (int i = 0; i < 16; i++) W32(A + 0x1000 + 4 * i, rnd());
        W32(0xb5445cu, A + 0x2000); W32(0xb544a0u, it % 10 ? rnd() % 5000 : 5455 + rnd() % 20);
        for (int i = 0; i < 4; i++) a[i] = A + 0x1000 + 16 * i; })
    RUN("seg_quad", 004f3300, nat_seg_quad, 60000, 7, 1, 0, {
        float r = 10.f; F(A + 0x1000, rf(r)); F(A + 0x1004, rf(r) + 12); F(A + 0x1008, rf(r)); F(A + 0x1010, rf(r)); F(A + 0x1014, rf(r) - 12); F(A + 0x1018, rf(r));
        float e = rf(3), g = rf(3); int fl = rnd() & 1;
        float v[4][3] = {{-9, e, -9}, {9, g, -9}, {9, g, 9}, {-9, e, 9}};
        for (int i = 0; i < 4; i++) memcpy(mb + A + 0x1020 + 16 * i, v[fl ? 3 - i : i], 12);
        a[0] = A + 0x1100; a[1] = A + 0x1000; a[2] = A + 0x1010; for (int i = 0; i < 4; i++) a[3 + i] = A + 0x1020 + 16 * i; })
    RUN("particle_fade", 00475fb0, nat_particle_fade, 20000, 1, 0, 0, {
        W32(ptd + 0x14, rnd()); W16(0x7143f7eu, rnd() % 200); F(0x7143f30u, 50 + rf(20)); F(0x7143f34u, rf(20)); F(0x7143f38u, 60 + rf(20));
        F(A + 0x1004, rf(100)); F(A + 0x1050, fabsf(rf(128))); F(A + 0x1054, rf(5)); a[0] = A + 0x1000; })
    RUN("fx_list_add", 00478150, nat_fx_list_add, 20000, 3, 1, 0, {
        int n = rnd() % 60; W16(0x7143f78u, n); F(0x7143f68u, fabsf(rf(30)) + .1f);
        for (int i = 0; i < n; i++) W32(0x7142140u + 0x2c * i + 0x28, rnd() % 90);
        for (int i = 0; i < 4; i++) W32(A + 0x1000 + 4 * i, rnd());
        a[0] = rnd() % 90; a[1] = A + 0x1000; a[2] = rnd(); })

    // Shadows: fake device (GetTransform only), a caster table entry, a strip of int16 vertices, empty polygon buffers.
    regs[0].n = ASZ;
    W32(0x72c610u, A + 0x500); W32(A + 0x500, A + 0x600); W32(A + 0x600 + 0x98, rt_host_addr(get_transform, "GetTransform"));
#define SHADOW_SETUP(cnt) \
        F(0x72c270u, it % 5 ? 5000.f : 60.f); \
        F(0x72c26cu, it % 4 ? fabsf(rf(20.f)) : -fabsf(rf(20.f))); \
        if (!it) caps = quads = 0; \
        rigid(A + 0x400, it % 3 ? 400.f : 30.f); rigid(A + 0x1000 + 0x78, 40.f); W32(0x8e439cu, A + 0x1000); \
        for (int i = 0; i < 3; i++) F(A + 0x10b8 + 4 * i, rf(120.f)); F(A + 0x10b8 + 12, 1.f); F(A + 0x10b8 + 16, fabsf(rf(300.f))); \
        for (int i = 0; i < 0x400; i += 2) W16(A + 0x2000 + i, (int)rf(60.f)); \
        W16(A + 0x2000, cnt); W32(0xb5445cu, A + 0x10000); W32(0xb544a0u, 0); W32(0xb54460u, A + 0x30000); W32(0xb544a8u, 0); \
        W8(0xb544beu, rnd() & 1 ? 1 : 0xff); \
        F(A + 0x700, rf(.2f)); F(A + 0x704, 1.f); F(A + 0x708, rf(.2f)); W32(0x8e43b4u, A + 0x700); \
        W32(0x8e43b0u, A + 0x720); W32(A + 0x728, rnd() & 1); F(0xb544b4u, rf(1.f));
    RUN("shadow_volume", 0048e140, nat_shadow_volume, 6000, 3, 0, 0, {
        SHADOW_SETUP(3 + rnd() % 30) a[0] = A + 0x2000; a[1] = 1; a[2] = 0; })
    RUN("shadow_strip", 0048f040, nat_shadow_strip, 6000, 3, 0, 0, {
        SHADOW_SETUP(3 + rnd() % 14) a[0] = A + 0x2000; a[1] = 1; a[2] = rnd() & 1 ? 4 : 3; })
    printf(total_bad ? "FAILED: %u differences\n" : "OK: no difference\n", total_bad);
    return total_bad != 0;
}

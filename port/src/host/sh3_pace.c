// Frame pacing. The game's limiter FUN_0041b2c0 runs on the game thread once per frame: it waits for [0x72c7e8]
// periods of 1/[0x72c790] s (60 when 0), counts the periods that passed into [0x72c7f4] (total [0x72c7f0]), and the
// game advances everything (animation, cutscenes) by that count. FUN_005f15e0 picks [0x72c7e8] = 1 (the PC's 60 fps),
// and 3 (20 fps, for up to 60 frames) as soon as one frame counted 3. The port presents at 30 fps with its own wait
// (fps_cap, d3d8/qgl.c): two limiters on two clocks. They drift against each other, so frames counted 1, 2 or 3 periods
// in turn (uneven animation), the drift ended in a 50 ms wait every few seconds, and a frame of 34 ms locked the game
// at 20 fps. Found in the console log of 25 November 2026; Enhanced Edition's game_fixes.c (matfsouza) describes the
// same limiter.
//
// Here the game thread waits for a whole number of display refreshes instead. What a scene too heavy for 30 fps does is
// picked in Options > Configuration > "Frame Rate" (the PC "Gamma Correction" row, sh3_texq_menu.c):
//   0 "Locked 30/20" (Vita default): 30 fps (two refreshes), or a steady 20 (three) while the scene cannot keep up. The
//     count is the beat, always. The limiter runs just before the present; the game reads its count after the present
//     (FUN_005f15e0 -> step [0xbcc630], clamped 1..3, then FUN_0060da50) and moves the next frame by it, and that frame
//     stays on screen as long as the limiter's next wait. Counting real time therefore moves each frame by the length
//     of the one before it, and the effects rubber-band when frames of 2 and 3 refreshes alternate. Counting the beat
//     moves each frame by the time it will be shown; a late frame is shown one refresh longer and that time is not made
//     up (one hitch and a little slow motion, no back and forth). Twenty is picked at 6 late frames out of the last 20
//     and left again by pick_level.
//   1 "Unlocked 30": never held at 20: a late frame is not delayed further, so heavy scenes run at whatever the Vita
//     manages between 20 and 30. Real time is counted (what a frame does not count stays in the game's own target
//     [0x72c808]), so the game keeps its speed; motion is uneven in those scenes, as described above.
//   2 "Unlocked 60": as 1 with one refresh as the shortest frame, so up to 60 fps. (In 0.1.0 it was the game's own
//     limiter, which holds 20 fps for up to 60 frames after one slow frame.)
// Saved as framerate=0|1|2 in sh3port.ini. SH3_PACE wins over it: 0 the game's limiter with the 30 fps cap (the build
// before this file), 1 locked, 2 unlocked, 3 uncapped.
// Elsewhere than the Vita the default is the game's limiter.
#include "rt.h"
#include "win32/win32.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <psp2/display.h>
#endif

#define G_VBLANKS   0x72c7e8u
#define G_REFRESH   0x72c790u
#define G_TARGET    0x72c808u
#define G_REMAINDER 0x72c810u
#define G_QPF       0x72c818u
#define G_QPC_MODE  0x72c820u
#define G_ELAPSED   0x72c7f4u
#define G_TOTAL     0x72c7f0u
#define G_WAITS     0x72c7f8u

extern uint64_t g_t_sleep;
void F_0041b2c0_orig(CPU *c);

static int level = 2;          // refreshes per frame
static unsigned st_count[5];   // frames that counted 0/1, 2, 3, 4, more periods
void pace_report(void) {
    static unsigned p[5];
    unsigned d[5];
    for (int i = 0; i < 5; i++) { d[i] = st_count[i] - p[i]; p[i] = st_count[i]; }
    if (d[0] + d[1] + d[2] + d[3] + d[4])
        rt_log("[pace] beat %d; frames by step: 1:%u 2:%u 3:%u 4:%u more:%u\n", level, d[0], d[1], d[2], d[3], d[4]);
}

// ---- mode: -1 the game's limiter with the 30 fps cap, 0 locked, 1 unlocked, 2 uncapped ----
static int g_mode = -2;        // -2: not read yet
static int g_restart;          // the mode changed: start the beat over
static int env_mode(void) {    // -2 when SH3_PACE is unset
    const char *e = getenv("SH3_PACE");
    if (!e || !*e) return -2;
    int v = atoi(e);
    return v <= 0 ? -1 : v >= 3 ? 2 : v - 1;
}
static int mode(void) {
    if (g_mode == -2) {
        int framerate_ini_value(void);
        int e = env_mode(), q = framerate_ini_value();
#ifdef __vita__
        g_mode = e != -2 ? e : q >= 0 && q <= 2 ? q : 0;
#else
        g_mode = e != -2 ? e : q >= 0 && q <= 2 ? q : -1;
#endif
        rt_log("[pace] mode %d: %s\n", g_mode, g_mode == 0 ? "locked, 30 or a steady 20" : g_mode == 1 ? "unlocked, up to 30"
               : g_mode == 2 ? "uncapped, up to 60" : "the game's limiter, 30 fps cap");
    }
    return g_mode;
}
int pace_get(void) { int m = mode(); return m < 0 ? 0 : m; }   // Options row value (the old limiter shows as Locked)
int pace_uncapped(void) { return mode() == 2; }                 // qgl.c fps_cap stays out of the way
void pace_set(int m) {
    if (m < 0 || m > 2 || mode() == m) return;
    g_mode = m; g_restart = 1;
    rt_log("[pace] mode %d (Options)\n", m);
}

// "Locked 30/20": 20 -> 30 as soon as the last `need` frames fit two refreshes, one in twenty excepted. need is 20 (one
// second at 20 fps) and grows to 40, then 60, when 30 did not last 5 s; 20 s at 30 bring it back to 20. The rule before
// (45 to 180 fast frames without a single slow one) kept scenes at 20 that slept half of every frame: 9 of the 20
// windows at 20 fps in the console log of 22 December 2026.
static void pick_level(double work) {
    static uint8_t late[60];   // the last frames, 1 = did not fit
    static unsigned at, n, since, need = 20;
    if (work < 0) { n = since = 0; need = 20; level = 2; return; }
    since++;
    late[at] = work > (level == 2 ? 2.05 : 1.95);
    at = (at + 1) % 60;
    if (n < 60) n++;
    unsigned span = level == 2 ? 20 : need, k = 0;
    for (unsigned i = 1; i <= (span < n ? span : n); i++) k += late[(at + 60 - i) % 60];
    if (level == 2) {
        if (since > 600) need = 20;
        if (k < 6) return;
        if (since < 150 && need < 60) need += 20;
        level = 3;
    } else {
        if (n < need || k > need / 20) return;
        level = 2;
    }
    n = since = 0;
    rt_log("[pace] %d refreshes per frame (30 again after %u frames that fit)\n", level, need);
}

static int vbl_started;
static void wait_periods(uint64_t target, uint64_t qpf, uint32_t hz) {
#ifdef __vita__
    (void)target; (void)qpf; (void)hz;
    static int last;
    int v = sceDisplayGetVcount();
    if (!vbl_started) { vbl_started = 1; last = v; return; }
    while (v - (last + level) < 0) { sceDisplayWaitVblankStart(); v = sceDisplayGetVcount(); }
    last = v;
#else
    uint64_t next = target + qpf * (unsigned)level / hz;
    w32_sleep_until(next);
    while (w32_qpc() < next) SDL_Delay(0);
#endif
}

void nat_frame_pace(CPU *c) {
    HOSTFN;
    int m = mode();
    uint64_t qpf = (uint64_t)R32(G_QPF) | (uint64_t)R32(G_QPF + 4) << 32;
    uint32_t hz = R32(G_REFRESH) ? R32(G_REFRESH) : 60;
    static uint64_t prev;
    if (m < 0 || !R32(G_VBLANKS) || !R8(G_QPC_MODE) || !qpf) { prev = 0; F_0041b2c0_orig(c); return; }
    if (g_restart) { g_restart = 0; prev = 0; vbl_started = 0; pick_level(-1); }
    int locked = m == 0;
    if (!locked) level = m == 2 ? 1 : 2;
    uint64_t target = (uint64_t)R32(G_TARGET) | (uint64_t)R32(G_TARGET + 4) << 32;
    uint64_t t0 = SDL_GetPerformanceCounter();
    uint64_t in = w32_qpc();
    int timed = prev && in > prev && in - prev < qpf / 4;   // longer: a load
    double work = timed ? (double)(in - prev) * hz / (double)qpf : 0;
    wait_periods(locked && prev ? prev : target, qpf, hz);
    if (c == g_main_cpu) g_t_sleep += SDL_GetPerformanceCounter() - t0;
    uint64_t now = w32_qpc();
    uint32_t n;
    if (locked) {
        // The frame being presented now was moved by the beat chosen at the previous call, and the wait above showed
        // its predecessor for that beat (or longer if it was late). The beat picked now is the next frame's step and
        // the next wait's length.
        if (timed) pick_level(work);
        n = (uint32_t)level;
        target = now;
    } else {
        if (now <= target) n = 1;                                       // ahead of the target: clock went back
        else {
            double p = (double)(now - target) * hz / (double)qpf;
            n = p > level - 0.75 && p < level + 0.75 ? (uint32_t)level : (uint32_t)(p + 0.5);
        }
        if (!n) n = 1;
        target = now > target ? target + (uint64_t)n * qpf / hz : now;   // the rounding error stays for the next frame
    }
    prev = now;
    W32(G_TARGET, (uint32_t)target); W32(G_TARGET + 4, (uint32_t)(target >> 32));
    W32(G_REMAINDER, 0); W32(G_REMAINDER + 4, 0);
    W32(G_ELAPSED, n);
    W32(G_WAITS, 0);
    W32(G_TOTAL, R32(G_TOTAL) + n);
    st_count[n <= 4 ? n - 1 : 4]++;
    c->eax = n; c->ecx = R32(G_TOTAL); c->edx = 0;
    c->esp += 4;   // ret
}
